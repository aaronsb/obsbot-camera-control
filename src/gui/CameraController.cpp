#include "CameraController.h"
#include <QThread>
#include <QDebug>
#include <QVersionNumber>
#include <QtConcurrentRun>
#include <algorithm>
#include <cerrno>

static constexpr int kDefaultWhiteBalanceKelvin = 4800;

static int clampToControlStep(int value, const CameraController::ParamRange &range)
{
    const auto offset = static_cast<qint64>(qBound(range.min, value, range.max)) - range.min;
    return static_cast<int>(range.min + offset / range.step * range.step);
}

CameraController::CameraController(QObject *parent)
    : QObject(parent)
    , m_connected(false)
    , m_settlingTimer(nullptr)
{
    m_currentState = {};
    m_cachedState = {};
    m_currentState.whiteBalanceKelvin = 5000;
    m_cachedState.whiteBalanceKelvin = 5000;
    m_lastRequestedWhiteBalance = static_cast<int>(Device::DevWhiteBalanceAuto);
    m_whiteBalanceFallbackActive = false;
    m_fallbackWhiteBalanceMode = static_cast<int>(Device::DevWhiteBalanceAuto);

    // Create settling timer
    m_settlingTimer = new QTimer(this);
    m_settlingTimer->setSingleShot(true);

    m_v4l2ScanTimer.setInterval(1000);
    connect(&m_v4l2ScanTimer, &QTimer::timeout, this, qOverload<>(&CameraController::connectToCamera));

    m_meetSe2RestartTimer.setInterval(500);
    connect(&m_meetSe2RestartTimer, &QTimer::timeout,
            this, &CameraController::pollMeetSe2Restart);

    connect(&m_meetSe2SleepBackgroundUpload, &QFutureWatcher<int>::finished, this, [this] {
        m_meetSe2SleepBackgroundUploadPending = false;
        if (m_connected && m_v4l2Only)
            updateV4l2State();
        if (const int result = m_meetSe2SleepBackgroundUpload.result())
            emit commandFailed(tr("Upload Sleep Background"), result);
    });

    connect(&m_portraitRotationRead, &QFutureWatcher<PortraitRotationRead>::finished, this, [this] {
        m_portraitRotationReadPending = false;
        const auto reading = m_portraitRotationRead.result();
        // A full status read or a disconnect may have superseded this result.
        if (reading.revision != m_portraitRotationRevision || !reading.degrees ||
            *reading.degrees == m_currentState.meetSe2PortraitRotation)
            return;

        m_currentState.meetSe2PortraitRotation = *reading.degrees;
        m_cachedState.meetSe2PortraitRotation = *reading.degrees;
        emit stateChanged(m_currentState);
    });

    resetControlRanges();
}

CameraController::~CameraController()
{
    m_meetSe2SleepBackgroundUpload.waitForFinished();
    // close() joins the SDK's detection threads, so no device-changed callback
    // can run once the controller is gone. Release the device first.
    m_device.reset();
    closeSdk();
}

void CameraController::closeSdk()
{
    if (!m_sdkDiscoveryStarted || m_sdkClosed)
        return;
    Devices::get().close();
    m_sdkClosed = true;
}

void CameraController::connectToCamera()
{
    if (m_connected || m_meetSe2Restart)
        return;
    if (tryConnectMeetSe2())
        return;

    // Defer SDK discovery until Linux exposes a camera that needs it. A Meet SE 2
    // can disappear during USB passthrough and return on a different video node.
    const auto sdkPath = m_selectedMeetSe2Port.empty() ? V4l2Backend::findOtherObsbotDevice() : std::string{};
    if (sdkPath.empty()) {
        waitForV4l2Device();
        return;
    }
    m_v4l2ScanTimer.stop();

    // Once the V4L2 fallback has closed the SDK it never reports a device again
    // in this process, so waiting for it would only delay the reconnect.
    if (m_sdkClosed) {
        connectV4l2(sdkPath);
        if (!m_connected)
            waitForV4l2Device();
        return;
    }

    auto onDevChanged = [this](std::string /*dev_sn*/, bool connected, void * /*param*/) {
        if (connected) {
            // SDK detection runs on its own thread. Marshal the connect onto the
            // Qt/main thread so we never touch m_device or emit signals off-thread.
            // Devices::close() can still deliver a pending event after the V4L2
            // fallback has taken the camera; the m_connected check drops it.
            QMetaObject::invokeMethod(this, [this]() {
                if (m_connected || m_v4l2ScanTimer.isActive() || m_meetSe2Restart || tryConnectMeetSe2())
                    return;
                auto dev = pickSdkDevice(Devices::get().getDevList());
                if (dev) connectSdkDevice(dev);
            }, Qt::QueuedConnection);
        } else {
            QMetaObject::invokeMethod(this, [this]() {
                if (m_v4l2Only) return;  // V4L2 path manages its own lifecycle
                m_connected = false;
                m_cameraInfo.connected = false;
                resetControlRanges();
                emit cameraDisconnected();
            }, Qt::QueuedConnection);
        }
    };

    m_sdkDiscoveryStarted = true;
    Devices::get().setDevChangedCallback(onDevChanged, nullptr);
    Devices::get().setEnableMdnsScan(false);

    auto dev = pickSdkDevice(Devices::get().getDevList());
    if (dev && !m_connected) {
        connectSdkDevice(dev);
    } else {
        // SDK USB detection is asynchronous and can take several seconds on some
        // devices (Tiny SE ~3.4s). Give it a grace period to report the device
        // before falling back to V4L2-only mode: the V4L2 fallback calls
        // Devices::close(), which permanently stops SDK detection for the whole
        // process and hides every SDK-only feature (AI tracking, HDR, etc.).
        startSdkGraceThenFallback();
    }
}

void CameraController::connectToCamera(const QString &devicePath)
{
    if (m_connected || m_meetSe2Restart)
        return;
    m_selectedDevicePath = devicePath;
    m_selectedMeetSe2Port = V4l2Backend::meetSe2UsbPort(devicePath.toStdString());
    connectToCamera();
}

bool CameraController::tryConnectMeetSe2()
{
    const auto path = m_selectedMeetSe2Port.empty()
        ? V4l2Backend::findMeetSe2Device(m_selectedDevicePath.toStdString())
        : V4l2Backend::findObsbotDevice(m_selectedMeetSe2Port);
    if (path.empty())
        return false;
    connectV4l2(path);
    return m_connected;
}

std::shared_ptr<Device> CameraController::pickSdkDevice(const std::list<std::shared_ptr<Device>> &list) const
{
    if (list.empty()) return nullptr;
    if (m_selectedDevicePath.isEmpty()) return list.front();

    for (const auto &dev : list) {
        if (QString::fromStdString(dev->videoDevPath()) == m_selectedDevicePath)
            return dev;
    }
    qDebug() << "CameraController: device" << m_selectedDevicePath
             << "not found in SDK list, using first available";
    return list.front();
}

void CameraController::connectSdkDevice(const std::shared_ptr<Device> &dev)
{
    if (m_sdkGraceTimer) m_sdkGraceTimer->stop();
    m_sdkGraceElapsedMs = 0;

    m_device = dev;
    m_v4l2Only = false;
    m_connected = true;
    m_cameraInfo.name = QString::fromStdString(m_device->devName());
    m_cameraInfo.serialNumber = QString::fromStdString(m_device->devSn());
    m_cameraInfo.version = QString::fromStdString(m_device->devVersion());
    m_cameraInfo.productType = m_device->productType();
    m_cameraInfo.connected = true;
    refreshControlRanges();
    emit cameraConnected(m_cameraInfo);
    updateState();
}

void CameraController::startSdkGraceThenFallback()
{
    static constexpr int kGraceTotalMs = 8000;  // > observed SDK detection latency
    static constexpr int kGraceStepMs = 250;

    if (!m_sdkGraceTimer) {
        m_sdkGraceTimer = new QTimer(this);
        m_sdkGraceTimer->setInterval(kGraceStepMs);
        connect(m_sdkGraceTimer, &QTimer::timeout, this, [this]() {
            if (m_connected) {  // SDK callback already connected us
                m_sdkGraceTimer->stop();
                m_sdkGraceElapsedMs = 0;
                return;
            }
            if (tryConnectMeetSe2())
                return;
            if (auto dev = pickSdkDevice(Devices::get().getDevList())) {
                m_sdkGraceTimer->stop();
                connectSdkDevice(dev);
                return;
            }
            m_sdkGraceElapsedMs += kGraceStepMs;
            if (m_sdkGraceElapsedMs >= kGraceTotalMs) {
                m_sdkGraceTimer->stop();
                m_sdkGraceElapsedMs = 0;
                if (!m_connected)
                    tryV4l2Fallback();  // no SDK device appeared; use V4L2
            }
        });
    }
    m_sdkGraceElapsedMs = 0;
    m_sdkGraceTimer->start();
}

void CameraController::tryV4l2Fallback()
{
    if (tryConnectMeetSe2())
        return;

    if (m_selectedMeetSe2Port.empty()) {
        const auto path = V4l2Backend::findOtherObsbotDevice();
        if (!path.empty())
            connectV4l2(path);
    }
    if (!m_connected)
        waitForV4l2Device();
}

void CameraController::waitForV4l2Device()
{
    if (!m_v4l2ScanTimer.isActive())
        m_v4l2ScanTimer.start();
}

void CameraController::connectV4l2(const std::string &devicePath, bool initializeWhiteBalance)
{
    if (m_connected || !m_v4l2.open(devicePath))
        return;

    if (m_sdkGraceTimer)
        m_sdkGraceTimer->stop();
    m_v4l2ScanTimer.stop();
    m_sdkGraceElapsedMs = 0;

    // Keep SDK discovery available for other cameras when using the known direct path.
    if (V4l2Backend::meetSe2UsbPort(devicePath).empty())
        closeSdk();

    m_connected = true;
    m_v4l2Only = true;
    m_v4l2DevicePath = QString::fromStdString(devicePath);

    std::string card = m_v4l2.cardName();
    auto colon = card.find(':');
    if (colon != std::string::npos)
        card = card.substr(0, colon);
    if (card.empty())
        card = "OBSBOT";
    m_cameraInfo.name = QString::fromStdString(card) + QStringLiteral(" (V4L2)");
    m_cameraInfo.serialNumber = QString();
    m_cameraInfo.version = QString::fromStdString(m_v4l2.getMeetSe2FirmwareVersion());
    m_cameraInfo.productType = -1;
    m_cameraInfo.connected = true;

    const auto controls = m_v4l2.getMeetSe2Controls();
    m_v4l2HdrSupported = controls.hdr.has_value();
    m_v4l2AutoFramingSupported = controls.autoFraming.has_value();
    m_currentState.hdrEnabled = controls.hdr.value_or(false);
    m_currentState.meetSe2FaceFocus = controls.faceFocus;
    m_cachedState.meetSe2FaceFocus = controls.faceFocus;
    m_currentState.meetSe2Mirror = controls.mirror;
    m_cachedState.meetSe2Mirror = controls.mirror;
    m_currentState.autoFramingEnabled = controls.autoFraming.value_or(false);
    m_currentState.meetSe2FramingMode = controls.framingMode.value_or(m_config.getSettings().meetSe2FramingMode);
    m_currentState.meetSe2Gestures = controls.gestures;
    m_currentState.meetSe2NoiseReduction = controls.noiseReduction;
    m_currentState.meetSe2AudioAutoGain = controls.audioAutoGain;
    m_currentState.meetSe2RadioDistance = controls.radioDistance;
    m_currentState.meetSe2MicrophoneEnabled = controls.microphoneEnabled;
    m_currentState.meetSe2StatusLightLevel = controls.statusLightLevel;
    m_cachedState.meetSe2StatusLightLevel = controls.statusLightLevel;
    const auto firmware = QVersionNumber::fromString(m_cameraInfo.version);
    m_currentState.meetSe2HighResolutionMode = firmware >= QVersionNumber{1, 4, 13, 1}
        ? m_v4l2.getMeetSe2HighResolutionMode() : std::nullopt;
    m_currentState.meetSe2AutoOrientation = m_v4l2.getMeetSe2AutoOrientation();
    m_cachedState.meetSe2HighResolutionMode = m_currentState.meetSe2HighResolutionMode;
    m_cachedState.meetSe2AutoOrientation = m_currentState.meetSe2AutoOrientation;
    m_currentState.meetSe2Sleeping = controls.sleeping;
    m_currentState.meetSe2SleepBackgroundIndex = controls.sleepBackgroundIndex;
    m_cachedState.meetSe2SleepBackgroundIndex = controls.sleepBackgroundIndex;
    m_currentState.meetSe2HasCustomSleepBackground = controls.hasCustomSleepBackground;
    m_cachedState.meetSe2HasCustomSleepBackground = controls.hasCustomSleepBackground;
    const auto wideTimer = controls.autoSleepSeconds ? m_v4l2.getMeetSe2WideAutoSleepSeconds() : std::nullopt;
    m_currentState.meetSe2AutoSleepSeconds = wideTimer ? wideTimer : controls.autoSleepSeconds;
    m_currentState.meetSe2AutoSleepLimit = wideTimer ? V4l2Backend::kMeetSe2AutoSleepLimit
                                                   : V4l2Backend::kMeetSe2LegacyAutoSleepLimit;
    m_cachedState.meetSe2AutoSleepSeconds = m_currentState.meetSe2AutoSleepSeconds;
    m_cachedState.meetSe2AutoSleepLimit = m_currentState.meetSe2AutoSleepLimit;
    m_currentState.meetSe2MicrophoneDuringSleep = controls.microphoneDuringSleep;
    m_currentState.meetSe2PortraitRotation = controls.portraitRotation.value_or(0);
    refreshV4l2ControlRanges();
    updateV4l2ImageState();

    if (initializeWhiteBalance) {
        m_v4l2.setWhiteBalanceAuto(false);
        m_v4l2.setWhiteBalanceTemperature(kDefaultWhiteBalanceKelvin);
    }

    emit cameraConnected(m_cameraInfo);
    updateV4l2State();
}

void CameraController::refreshV4l2ControlRanges()
{
    auto convert = [](V4l2Backend::ControlRange r) -> ParamRange {
        return {r.min, r.max, r.step, r.defaultValue, r.valid};
    };
    const auto writableRange = [&convert](V4l2Backend::ControlRange range, bool allowNegative = false) {
        return range.writable && (allowNegative || range.min >= 0) && range.max >= range.min && range.step > 0
            ? convert(range) : ParamRange{};
    };

    m_brightnessRange = convert(m_v4l2.getBrightnessRange());
    m_contrastRange = convert(m_v4l2.getContrastRange());
    m_saturationRange = convert(m_v4l2.getSaturationRange());
    m_whiteBalanceKelvinRange = convert(m_v4l2.getWhiteBalanceTemperatureRange());
    m_v4l2RedBalanceRange = writableRange(m_v4l2.queryRange(V4L2_CID_RED_BALANCE));
    m_v4l2BlueBalanceRange = writableRange(m_v4l2.queryRange(V4L2_CID_BLUE_BALANCE));
    m_v4l2ExposureModes = m_v4l2.queryMenuValues(V4L2_CID_EXPOSURE_AUTO);
    m_v4l2PowerLineFrequencies = m_v4l2.queryMenuValues(V4L2_CID_POWER_LINE_FREQUENCY);
    const auto shutterRange = writableRange(m_v4l2.queryRange(V4L2_CID_EXPOSURE_ABSOLUTE));
    m_v4l2ShutterRange = shutterRange.min > 0 ? shutterRange : ParamRange{};
    const bool hasManualExposure = std::find(m_v4l2ExposureModes.begin(), m_v4l2ExposureModes.end(),
                                             V4L2_EXPOSURE_MANUAL) != m_v4l2ExposureModes.end();
    m_v4l2GainRange = hasManualExposure ? writableRange(m_v4l2.queryRange(V4L2_CID_GAIN)) : ParamRange{};
    m_v4l2SharpnessRange = writableRange(m_v4l2.queryRange(V4L2_CID_SHARPNESS));
    m_v4l2HueRange = writableRange(m_v4l2.queryRange(V4L2_CID_HUE), true);
    m_v4l2BacklightCompensationRange = writableRange(m_v4l2.queryRange(V4L2_CID_BACKLIGHT_COMPENSATION));
    if (std::none_of(m_v4l2ExposureModes.begin(), m_v4l2ExposureModes.end(), [this](int mode) {
        return canSetBacklightCompensation(mode);
    })) {
        m_v4l2BacklightCompensationRange = {};
    }

    m_supportedWhiteBalanceTypes.clear();
    m_supportedWhiteBalanceTypes.push_back(static_cast<int>(Device::DevWhiteBalanceAuto));
    m_supportedWhiteBalanceTypes.push_back(static_cast<int>(Device::DevWhiteBalanceManual));
}

void CameraController::updateV4l2State()
{
    if (!m_v4l2.isOpen())
        return;

    if (m_currentState.meetSe2AutoOrientation) {
        if (const auto orientation = m_v4l2.getMeetSe2AutoOrientation()) {
            m_currentState.meetSe2AutoOrientation = orientation;
            m_cachedState.meetSe2AutoOrientation = orientation;
        }
    }

    if (m_v4l2HdrSupported || m_v4l2AutoFramingSupported || m_currentState.meetSe2FaceFocus ||
        m_currentState.meetSe2Mirror ||
        m_currentState.meetSe2NoiseReduction || m_currentState.meetSe2AudioAutoGain ||
        m_currentState.meetSe2RadioDistance || m_currentState.meetSe2MicrophoneEnabled ||
        m_currentState.meetSe2StatusLightLevel || m_currentState.meetSe2AutoSleepSeconds ||
        m_currentState.meetSe2SleepBackgroundIndex) {
        const auto controls = m_v4l2.getMeetSe2Controls();
        if (m_v4l2HdrSupported && controls.hdr)
            m_currentState.hdrEnabled = *controls.hdr;
        if (controls.faceFocus) {
            m_currentState.meetSe2FaceFocus = controls.faceFocus;
            m_cachedState.meetSe2FaceFocus = controls.faceFocus;
        }
        if (controls.mirror) {
            m_currentState.meetSe2Mirror = controls.mirror;
            m_cachedState.meetSe2Mirror = controls.mirror;
        }
        if (controls.portraitRotation) {
            ++m_portraitRotationRevision;
            m_currentState.meetSe2PortraitRotation = *controls.portraitRotation;
        }
        if (m_v4l2AutoFramingSupported && m_v4l2AutoFramingSettle.hasExpired()) {
            if (controls.autoFraming)
                m_currentState.autoFramingEnabled = *controls.autoFraming;
            if (controls.framingMode)
                m_currentState.meetSe2FramingMode = *controls.framingMode;
        }
        if (controls.gestures) {
            if (m_currentState.meetSe2Gestures == controls.gestures) {
                m_meetSe2GestureSettle = QDeadlineTimer();
            } else if (m_meetSe2GestureSettle.hasExpired()) {
                m_currentState.meetSe2Gestures = controls.gestures;
            }
        }
        if (controls.noiseReduction) {
            m_currentState.meetSe2NoiseReduction = controls.noiseReduction;
            m_cachedState.meetSe2NoiseReduction = controls.noiseReduction;
        }
        if (controls.audioAutoGain) {
            m_currentState.meetSe2AudioAutoGain = controls.audioAutoGain;
            m_cachedState.meetSe2AudioAutoGain = controls.audioAutoGain;
        }
        if (controls.radioDistance) {
            m_currentState.meetSe2RadioDistance = controls.radioDistance;
            m_cachedState.meetSe2RadioDistance = controls.radioDistance;
        }
        if (controls.microphoneEnabled) {
            m_currentState.meetSe2MicrophoneEnabled = controls.microphoneEnabled;
            m_cachedState.meetSe2MicrophoneEnabled = controls.microphoneEnabled;
        }
        if (controls.statusLightLevel) {
            m_currentState.meetSe2StatusLightLevel = controls.statusLightLevel;
            m_cachedState.meetSe2StatusLightLevel = controls.statusLightLevel;
        }
        if (controls.sleeping) {
            m_currentState.meetSe2Sleeping = controls.sleeping;
            m_cachedState.meetSe2Sleeping = controls.sleeping;
        }
        if (controls.sleepBackgroundIndex) {
            m_currentState.meetSe2SleepBackgroundIndex = controls.sleepBackgroundIndex;
            m_cachedState.meetSe2SleepBackgroundIndex = controls.sleepBackgroundIndex;
            m_currentState.meetSe2HasCustomSleepBackground = controls.hasCustomSleepBackground;
            m_cachedState.meetSe2HasCustomSleepBackground = controls.hasCustomSleepBackground;
        }
        const auto autoSleepSeconds = m_currentState.meetSe2AutoSleepLimit == V4l2Backend::kMeetSe2AutoSleepLimit
            ? m_v4l2.getMeetSe2WideAutoSleepSeconds() : controls.autoSleepSeconds;
        if (autoSleepSeconds) {
            m_currentState.meetSe2AutoSleepSeconds = autoSleepSeconds;
            m_cachedState.meetSe2AutoSleepSeconds = autoSleepSeconds;
        }
        if (controls.microphoneDuringSleep) {
            m_currentState.meetSe2MicrophoneDuringSleep = controls.microphoneDuringSleep;
            m_cachedState.meetSe2MicrophoneDuringSleep = controls.microphoneDuringSleep;
        }
    }

    m_currentState.brightness = m_v4l2.getBrightness();
    m_currentState.contrast = m_v4l2.getContrast();
    m_currentState.saturation = m_v4l2.getSaturation();

    const auto autoWhiteBalance = m_v4l2.getControlValue(V4L2_CID_AUTO_WHITE_BALANCE);
    if (autoWhiteBalance == 1)
        m_currentState.whiteBalance = static_cast<int>(Device::DevWhiteBalanceAuto);
    else if (autoWhiteBalance == 0 && m_currentState.whiteBalance != Config::kManualWhiteBalanceChannels)
        m_currentState.whiteBalance = static_cast<int>(Device::DevWhiteBalanceManual);
    if (autoWhiteBalance == 0 && m_currentState.whiteBalance != Config::kManualWhiteBalanceChannels) {
        const int kelvin = m_v4l2.getWhiteBalanceTemperature();
        if (kelvin > 0)
            m_currentState.whiteBalanceKelvin = kelvin;
    }
    if (m_currentState.whiteBalance == Config::kManualWhiteBalanceChannels) {
        if (const auto channels = m_v4l2.getWhiteBalanceChannels())
            m_currentState.whiteBalanceChannels = channels;
    }
    updateV4l2ImageState();

    auto zoomRange = m_v4l2.getZoomRange();
    int zoomMax = zoomRange.valid ? zoomRange.max : 100;
    int zoomRaw = m_v4l2.getZoomAbsolute();
    m_currentState.zoom = (zoomMax > 0) ? (static_cast<double>(zoomRaw) / zoomMax + 1.0) : 1.0;

    auto panRange = m_v4l2.getPanRange();
    auto tiltRange = m_v4l2.getTiltRange();
    if (panRange.valid && panRange.max != 0)
        m_currentState.pan = qBound(-1.0, static_cast<double>(m_v4l2.getPanAbsolute()) / panRange.max, 1.0);
    if (tiltRange.valid && tiltRange.max != 0)
        m_currentState.tilt = qBound(-1.0, static_cast<double>(m_v4l2.getTiltAbsolute()) / tiltRange.max, 1.0);

    m_currentState.autoFocusEnabled = m_v4l2.getAutoFocus();
    m_currentState.manualFocusValue = m_v4l2.getFocusAbsolute();

    emit stateChanged(m_currentState);
}

void CameraController::updateV4l2ImageState()
{
    const auto readMenu = [this](uint32_t id, const std::vector<int> &values, int &state) {
        if (values.empty())
            return;
        const int value = m_v4l2.getControl(id);
        if (std::find(values.begin(), values.end(), value) != values.end())
            state = value;
    };
    const auto readValue = [this](uint32_t id, const ParamRange &range, int &state) {
        if (!range.valid)
            return;
        const int value = m_v4l2.getControl(id);
        if (value >= range.min && value <= range.max)
            state = value;
    };
    readMenu(V4L2_CID_EXPOSURE_AUTO, m_v4l2ExposureModes, m_currentState.exposureMode);
    readMenu(V4L2_CID_POWER_LINE_FREQUENCY, m_v4l2PowerLineFrequencies, m_currentState.powerLineFrequency);
    if (canSetShutterTime(m_currentState.exposureMode))
        readValue(V4L2_CID_EXPOSURE_ABSOLUTE, m_v4l2ShutterRange, m_currentState.shutterTime);
    if (canSetGain(m_currentState.exposureMode)) {
        readValue(V4L2_CID_GAIN, m_v4l2GainRange, m_currentState.gain);
    } else if (m_v4l2GainRange.valid) {
        const auto savedGain = m_config.getSettings().v4l2Gain;
        if (savedGain)
            m_currentState.gain = clampToControlStep(*savedGain, m_v4l2GainRange);
    }
    readValue(V4L2_CID_SHARPNESS, m_v4l2SharpnessRange, m_currentState.sharpness);
    readValue(V4L2_CID_BACKLIGHT_COMPENSATION, m_v4l2BacklightCompensationRange, m_currentState.backlightCompensation);
    if (m_v4l2HueRange.valid) {
        const auto hue = m_v4l2.getControlValue(V4L2_CID_HUE);
        if (hue && *hue >= m_v4l2HueRange.min && *hue <= m_v4l2HueRange.max)
            m_currentState.hue = hue;
    }

    m_cachedState.exposureMode = m_currentState.exposureMode;
    m_cachedState.shutterTime = m_currentState.shutterTime;
    m_cachedState.powerLineFrequency = m_currentState.powerLineFrequency;
    m_cachedState.gain = m_currentState.gain;
    m_cachedState.sharpness = m_currentState.sharpness;
    m_cachedState.backlightCompensation = m_currentState.backlightCompensation;
    m_cachedState.hue = m_currentState.hue;
}

void CameraController::disconnectFromCamera()
{
    if (m_meetSe2Restart)
        finishMeetSe2Restart({});
    if (m_sdkGraceTimer) m_sdkGraceTimer->stop();
    m_v4l2ScanTimer.stop();
    m_sdkGraceElapsedMs = 0;

    if (m_connected) {
        if (m_v4l2Only) {
            ++m_portraitRotationRevision;
            m_v4l2.close();
            m_v4l2Only = false;
            m_v4l2HdrSupported = false;
            m_v4l2AutoFramingSupported = false;
            m_v4l2AutoFramingSettle = QDeadlineTimer();
            m_currentState.meetSe2Gestures.reset();
            m_currentState.meetSe2FaceFocus.reset();
            m_cachedState.meetSe2FaceFocus.reset();
            m_currentState.meetSe2Mirror.reset();
            m_cachedState.meetSe2Mirror.reset();
            m_currentState.meetSe2NoiseReduction.reset();
            m_currentState.meetSe2AudioAutoGain.reset();
            m_currentState.meetSe2RadioDistance.reset();
            m_currentState.meetSe2MicrophoneEnabled.reset();
            m_currentState.meetSe2HighResolutionMode.reset();
            m_currentState.meetSe2AutoOrientation.reset();
            m_currentState.meetSe2StatusLightLevel.reset();
            m_currentState.meetSe2Sleeping.reset();
            m_currentState.meetSe2SleepBackgroundIndex.reset();
            m_currentState.meetSe2HasCustomSleepBackground = false;
            m_currentState.meetSe2AutoSleepSeconds.reset();
            m_currentState.meetSe2MicrophoneDuringSleep.reset();
            m_cachedState.meetSe2NoiseReduction.reset();
            m_cachedState.meetSe2AudioAutoGain.reset();
            m_cachedState.meetSe2RadioDistance.reset();
            m_cachedState.meetSe2MicrophoneEnabled.reset();
            m_cachedState.meetSe2HighResolutionMode.reset();
            m_cachedState.meetSe2AutoOrientation.reset();
            m_cachedState.meetSe2StatusLightLevel.reset();
            m_cachedState.meetSe2Sleeping.reset();
            m_cachedState.meetSe2SleepBackgroundIndex.reset();
            m_cachedState.meetSe2HasCustomSleepBackground = false;
            m_cachedState.meetSe2AutoSleepSeconds.reset();
            m_cachedState.meetSe2MicrophoneDuringSleep.reset();
            m_meetSe2GestureSettle = QDeadlineTimer();
        } else {
            m_device.reset();
        }
        m_connected = false;
        m_cameraInfo.connected = false;
        resetControlRanges();

        emit cameraDisconnected();
    }
}

QString CameraController::getVideoDevicePath() const
{
    if (m_v4l2Only)
        return m_v4l2DevicePath;
    if (m_connected && m_device)
        return QString::fromStdString(m_device->videoDevPath());
    return QString();
}

QMap<QString, QString> CameraController::getSerialsByDevicePath() const
{
    QMap<QString, QString> result;
    if (!m_sdkDiscoveryStarted || m_sdkClosed || m_v4l2Only)
        return result;
    const auto dev_list = Devices::get().getDevList();
    for (const auto &dev : dev_list) {
        const QString path = QString::fromStdString(dev->videoDevPath());
        const QString serial = QString::fromStdString(dev->devSn());
        if (!path.isEmpty() && !serial.isEmpty())
            result.insert(path, serial);
    }
    return result;
}

CameraController::CameraState CameraController::getCurrentState()
{
    if (m_connected && !isSettling()) {
        if (m_v4l2Only)
            updateV4l2State();
        else
            updateState();
    }
    return isSettling() ? m_cachedState : m_currentState;
}

void CameraController::pollMeetSe2Orientation()
{
    if (!hasV4l2AutoFraming() || m_portraitRotationReadPending)
        return;

    m_portraitRotationReadPending = true;
    m_portraitRotationRead.setFuture(QtConcurrent::run(
        [devicePath = m_v4l2.devicePath(), revision = m_portraitRotationRevision] {
            V4l2Backend camera;
            if (!camera.open(devicePath))
                return PortraitRotationRead{revision, std::nullopt};
            return PortraitRotationRead{revision, camera.getMeetSe2Controls().portraitRotation};
        }));
}

bool CameraController::hasTiny2Capabilities() const
{
    return isTiny2Family();
}

bool CameraController::enableAutoFraming(bool enabled)
{
    if (!m_connected) return false;

    if (m_v4l2Only) {
        if (!m_v4l2AutoFramingSupported)
            return false;
        if (m_currentState.autoFramingEnabled == enabled)
            return true;

        return setV4l2AutoFraming(enabled, m_currentState.meetSe2FramingMode);
    }

    if (enabled) {
        // Step 1: Set MediaMode to AutoFrame
        if (!executeCommand("Set MediaMode to AutoFrame", [this]() {
            return m_device->cameraSetMediaModeU(Device::MediaModeAutoFrame);
        })) {
            return false;
        }

        // Step 2: Set auto-framing mode after a brief delay (non-blocking)
        QTimer::singleShot(500, [this]() {
            executeCommand("Set AutoFraming mode", [this]() {
                return m_device->cameraSetAutoFramingModeU(Device::AutoFrmSingle, Device::AutoFrmUpperBody);
            });
        });

        // Restore auto focus when auto-framing is enabled; keep the manual
        // position for when the user goes back to manual focus
        setFocusAbsolute(m_currentState.manualFocusValue, true);

        m_currentState.autoFramingEnabled = true;
        emit stateChanged(m_currentState);
        return true;  // First command succeeded, second is pending
    } else {
        bool success = executeCommand("Disable AutoFraming", [this]() {
            return m_device->cameraSetMediaModeU(Device::MediaModeNormal);
        });
        if (success) {
            // Leave focus as it is: turning tracking off is not a request
            // for manual focus.
            m_currentState.autoFramingEnabled = false;
            emit stateChanged(m_currentState);
        }
        return success;
    }
}

void CameraController::reapplyV4l2AutoFraming()
{
    if (hasV4l2AutoFraming())
        setV4l2AutoFraming(m_currentState.autoFramingEnabled, m_currentState.meetSe2FramingMode);
}

bool CameraController::setMeetSe2FramingMode(MeetSe2FramingMode mode)
{
    if (!hasV4l2AutoFraming() || !applyAutoFraming(m_currentState.autoFramingEnabled, mode))
        return false;

    auto settings = m_config.getSettings();
    settings.meetSe2FramingMode = mode;
    m_config.setSettings(settings);
    return true;
}

bool CameraController::setMeetSe2Gestures(const V4l2Backend::MeetSe2GestureChange &change)
{
    V4l2Backend::MeetSe2GestureSettings requested{};
    if (!hasMeetSe2Gestures() ||
        !executeCommand(tr("Set Camera Gesture Settings"), [this, &change, &requested]() {
            return m_v4l2.updateMeetSe2Gestures(change, requested);
        })) {
        return false;
    }

    m_meetSe2GestureSettle.setRemainingTime(2000);
    m_currentState.meetSe2Gestures = requested;
    m_cachedState.meetSe2Gestures = requested;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::applyAutoFraming(bool enabled, MeetSe2FramingMode mode)
{
    if (!hasV4l2AutoFraming())
        return enableAutoFraming(enabled);

    if (m_currentState.autoFramingEnabled != enabled ||
        (enabled && m_currentState.meetSe2FramingMode != mode))
        return setV4l2AutoFraming(enabled, mode);

    if (m_currentState.meetSe2FramingMode != mode) {
        m_currentState.meetSe2FramingMode = mode;
        m_cachedState.meetSe2FramingMode = mode;
        emit stateChanged(m_currentState);
    }
    return true;
}

bool CameraController::setV4l2AutoFraming(bool enabled, MeetSe2FramingMode mode)
{
    const QString description = enabled ? tr("Set Auto-Framing Mode") : tr("Disable Auto-Framing");
    const auto requested = enabled ? std::optional<MeetSe2FramingMode>(mode) : std::nullopt;
    if (!executeCommand(description, [this, requested]() {
        return m_v4l2.setMeetSe2AutoFraming(requested);
    })) {
        return false;
    }

    // The Meet SE 2 can keep reporting its old framing state for up to three seconds.
    m_v4l2AutoFramingSettle.setRemainingTime(3500);
    m_currentState.autoFramingEnabled = enabled;
    m_cachedState.autoFramingEnabled = enabled;
    m_currentState.meetSe2FramingMode = mode;
    m_cachedState.meetSe2FramingMode = mode;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setAiMode(int mode, int subMode)
{
    if (!m_connected || m_v4l2Only) return false;

    auto workMode = static_cast<Device::AiWorkModeType>(mode);
    bool success = executeCommand("Set AI Mode", [this, workMode, subMode]() {
        return m_device->cameraSetAiModeU(workMode, subMode);
    });

    if (success) {
        m_currentState.aiMode = mode;
        m_currentState.aiSubMode = subMode;
        m_currentState.autoFramingEnabled = (mode != Device::AiWorkModeNone);
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::setAutoZoom(bool enabled)
{
    if (!m_connected || m_v4l2Only) return false;

    bool success = executeCommand(enabled ? "Enable Auto Zoom" : "Disable Auto Zoom", [this, enabled]() {
        return m_device->aiSetAiAutoZoomR(enabled);
    });

    if (success) {
        m_currentState.autoZoomEnabled = enabled;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::setTrackSpeed(int speedMode)
{
    if (!m_connected || m_v4l2Only) return false;

    auto speed = static_cast<Device::AiTrackSpeedType>(speedMode);
    bool success = executeCommand("Set Tracking Speed", [this, speed]() {
        return m_device->aiSetTrackSpeedTypeR(speed);
    });

    if (success) {
        m_currentState.trackSpeedMode = speedMode;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::setAudioAutoGain(bool enabled)
{
    if (!m_connected || m_v4l2Only) return false;

    bool success = executeCommand(enabled ? "Enable Audio Auto Gain" : "Disable Audio Auto Gain", [this, enabled]() {
        return m_device->cameraSetAudioAutoGainU(enabled);
    });

    if (success) {
        m_currentState.audioAutoGainEnabled = enabled;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::setMeetSe2NoiseReduction(V4l2Backend::MeetSe2NoiseReduction level)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2NoiseReduction)
        return false;
    if (!executeCommand(tr("Set Microphone Noise Reduction"), [this, level]() {
        return m_v4l2.setMeetSe2NoiseReduction(level);
    })) {
        return false;
    }

    m_currentState.meetSe2NoiseReduction = level;
    m_cachedState.meetSe2NoiseReduction = level;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setMeetSe2AudioAutoGain(bool enabled)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2AudioAutoGain.has_value())
        return false;
    if (!executeCommand(tr("Set Microphone Auto Gain"), [this, enabled]() {
        return m_v4l2.setMeetSe2AudioAutoGain(enabled);
    })) {
        return false;
    }

    m_currentState.meetSe2AudioAutoGain = enabled;
    m_cachedState.meetSe2AudioAutoGain = enabled;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setMeetSe2RadioDistance(V4l2Backend::MeetSe2RadioDistance distance)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2RadioDistance)
        return false;
    if (!executeCommand(tr("Set Microphone Radio Distance"), [this, distance]() {
        return m_v4l2.setMeetSe2RadioDistance(distance);
    })) {
        return false;
    }

    m_currentState.meetSe2RadioDistance = distance;
    m_cachedState.meetSe2RadioDistance = distance;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setMeetSe2Sleeping(bool sleeping)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2Sleeping)
        return false;
    return executeCommand(sleeping ? tr("Put Webcam to Sleep") : tr("Wake Webcam"), [this, sleeping]() {
        return m_v4l2.setMeetSe2Sleeping(sleeping);
    });
}

bool CameraController::setMeetSe2SleepBackground(int index)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2SleepBackgroundIndex ||
        m_meetSe2SleepBackgroundUploadPending)
        return false;
    if (!executeCommand(tr("Set Sleep Background"), [this, index]() {
        return m_v4l2.setMeetSe2SleepBackground(index);
    }))
        return false;

    m_currentState.meetSe2SleepBackgroundIndex = index;
    m_cachedState.meetSe2SleepBackgroundIndex = index;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::canUploadMeetSe2SleepBackground() const
{
    return m_connected && m_v4l2Only && m_currentState.meetSe2SleepBackgroundIndex &&
           QVersionNumber::fromString(m_cameraInfo.version) >= QVersionNumber{1, 4, 13, 1};
}

bool CameraController::uploadMeetSe2SleepBackground(const QByteArray &jpeg)
{
    if (!canUploadMeetSe2SleepBackground() || m_meetSe2SleepBackgroundUploadPending)
        return false;
    const auto path = m_v4l2.devicePath();
    const auto address = V4l2Backend::meetSe2UsbAddress(path);
    if (address.empty())
        return false;

    m_meetSe2SleepBackgroundUploadPending = true;
    m_meetSe2SleepBackgroundUpload.setFuture(QtConcurrent::run([path, address, jpeg] {
        V4l2Backend camera;
        if (V4l2Backend::meetSe2UsbAddress(path) != address || !camera.open(path))
            return -ENODEV;
        return camera.uploadMeetSe2SleepBackground(reinterpret_cast<const uint8_t *>(jpeg.constData()), jpeg.size());
    }));
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setMeetSe2AutoSleepSeconds(int seconds)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2AutoSleepSeconds)
        return false;
    const bool wideTimer = m_currentState.meetSe2AutoSleepLimit == V4l2Backend::kMeetSe2AutoSleepLimit;
    const bool success = executeCommand(tr("Set Auto Sleep"), [this, seconds, wideTimer]() {
        return m_v4l2.setMeetSe2AutoSleepSeconds(seconds, wideTimer);
    });
    updateV4l2State();
    return success;
}

bool CameraController::setMeetSe2MicrophoneDuringSleep(bool enabled)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2MicrophoneDuringSleep ||
        m_currentState.meetSe2MicrophoneEnabled != true)
        return false;
    const bool success = executeCommand(tr("Set Microphone During Sleep"), [this, enabled]() {
        return m_v4l2.setMeetSe2MicrophoneDuringSleep(enabled);
    });
    updateV4l2State();
    return success;
}

bool CameraController::setMeetSe2MicrophoneEnabled(bool enabled)
{
    return changeMeetSe2RestartSetting(MeetSe2RestartSetting::Microphone, enabled);
}

bool CameraController::setMeetSe2HighResolutionMode(bool enabled)
{
    return changeMeetSe2RestartSetting(MeetSe2RestartSetting::HighResolutionMode, enabled);
}

bool CameraController::setMeetSe2AutoOrientation(bool enabled)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2AutoOrientation)
        return false;
    if (m_currentState.meetSe2AutoOrientation == enabled)
        return true;
    if (!executeCommand(tr("Change Camera Auto Orientation"), [this, enabled] {
        return m_v4l2.setMeetSe2AutoOrientation(enabled);
    }))
        return false;

    m_currentState.meetSe2AutoOrientation = enabled;
    m_cachedState.meetSe2AutoOrientation = enabled;
    updateV4l2State();
    return true;
}

bool CameraController::setMeetSe2StatusLightLevel(int level)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2StatusLightLevel)
        return false;
    if (!executeCommand(tr("Set Camera Status Light"), [this, level]() {
        return m_v4l2.setMeetSe2StatusLightLevel(level);
    }))
        return false;

    m_currentState.meetSe2StatusLightLevel = level;
    m_cachedState.meetSe2StatusLightLevel = level;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::changeMeetSe2RestartSetting(MeetSe2RestartSetting setting, bool enabled)
{
    if (!m_connected || !m_v4l2Only || m_meetSe2Restart || m_meetSe2SleepBackgroundUploadPending)
        return false;
    const bool microphone = setting == MeetSe2RestartSetting::Microphone;
    const auto current = microphone ? m_currentState.meetSe2MicrophoneEnabled : m_currentState.meetSe2HighResolutionMode;
    if (!current)
        return false;
    if (current == enabled)
        return true;

    const auto devicePath = m_v4l2.devicePath();
    const auto usbPort = V4l2Backend::meetSe2UsbPort(devicePath);
    const auto oldAddress = V4l2Backend::meetSe2UsbAddress(devicePath);
    const auto description = microphone ? tr("Change Microphone State") : tr("Change High-Resolution Mode");
    if (!executeCommand(description, [this, microphone, enabled, &usbPort, &oldAddress]() {
        if (usbPort.empty() || oldAddress.empty())
            return -ENODEV;
        return microphone ? m_v4l2.setMeetSe2MicrophoneEnabled(enabled) : m_v4l2.setMeetSe2HighResolutionMode(enabled);
    })) {
        return false;
    }

    emit meetSe2RestartStarted();
    disconnectFromCamera();
    m_meetSe2Restart = MeetSe2Restart{usbPort, oldAddress, setting, enabled, QDeadlineTimer(45000)};
    m_meetSe2RestartTimer.start();
    return true;
}

void CameraController::pollMeetSe2Restart()
{
    const auto &restart = *m_meetSe2Restart;
    const bool microphone = restart.setting == MeetSe2RestartSetting::Microphone;
    if (restart.deadline.hasExpired()) {
        finishMeetSe2Restart(microphone ? tr("The webcam did not reconnect after the microphone setting changed.")
                                        : tr("The webcam did not reconnect after High-Resolution Mode changed."));
        return;
    }

    const auto path = V4l2Backend::findObsbotDevice(restart.usbPort);
    if (path.empty())
        return;
    // The old video node can still be present while the firmware prepares to restart.
    const auto address = V4l2Backend::meetSe2UsbAddress(path);
    if (address.empty() || address == restart.oldAddress)
        return;

    V4l2Backend camera;
    if (!camera.open(path))
        return;
    const auto actual = microphone ? camera.getMeetSe2Controls().microphoneEnabled : camera.getMeetSe2HighResolutionMode();
    if (!actual)
        return;

    const bool enabled = restart.enabled;
    connectV4l2(path);
    if (!m_connected)
        return;

    const auto error = microphone ? tr("The webcam reconnected, but its microphone setting did not match the requested value.")
                                  : tr("The webcam reconnected, but High-Resolution Mode did not match the requested value.");
    finishMeetSe2Restart(actual == enabled ? QString{} : error);
}

void CameraController::finishMeetSe2Restart(const QString &error)
{
    m_meetSe2RestartTimer.stop();
    m_meetSe2Restart.reset();
    emit meetSe2RestartFinished(error);
}

bool CameraController::setPanTilt(double pan, double tilt)
{
    if (!m_connected) return false;
    if (hasV4l2AutoFraming() && m_currentState.autoFramingEnabled)
        return false;

    pan = qBound(-1.0, pan, 1.0);
    tilt = qBound(-1.0, tilt, 1.0);

    bool success;
    if (m_v4l2Only) {
        auto panRange = m_v4l2.getPanRange();
        auto tiltRange = m_v4l2.getTiltRange();
        int panVal = static_cast<int>(pan * panRange.max);
        int tiltVal = static_cast<int>(tilt * tiltRange.max);
        success = m_v4l2.setPanAbsolute(panVal) && m_v4l2.setTiltAbsolute(tiltVal);
    } else {
        success = executeCommand("Set Pan/Tilt", [this, pan, tilt]() {
            return m_device->cameraSetPanTiltAbsolute(pan, tilt);
        });
    }

    if (success) {
        m_currentState.pan = pan;
        m_currentState.tilt = tilt;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::adjustPan(double delta)
{
    double newPan = m_currentState.pan + delta;
    return setPanTilt(newPan, m_currentState.tilt);
}

bool CameraController::adjustTilt(double delta)
{
    double newTilt = m_currentState.tilt + delta;
    return setPanTilt(m_currentState.pan, newTilt);
}

bool CameraController::setZoom(double zoom)
{
    if (!m_connected) return false;
    if (hasV4l2AutoFraming() && m_currentState.autoFramingEnabled)
        return false;

    zoom = qBound(1.0, zoom, 2.0);

    bool success;
    if (m_v4l2Only) {
        auto zoomRange = m_v4l2.getZoomRange();
        int zoomMax = zoomRange.valid ? zoomRange.max : 100;
        int v4l2Zoom = static_cast<int>((zoom - 1.0) * zoomMax);
        success = m_v4l2.setZoomAbsolute(v4l2Zoom);
    } else {
        uint32_t zoomRatio = static_cast<uint32_t>(zoom * 100);
        success = executeCommand("Set Zoom", [this, zoomRatio]() {
            return m_device->cameraSetZoomWithSpeedAbsoluteR(zoomRatio, 255);
        });
    }

    if (success) {
        m_currentState.zoom = zoom;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::centerView()
{
    return setPanTilt(0.0, 0.0);
}

bool CameraController::setHDR(bool enabled)
{
    if (!m_connected) return false;

    const QString description = enabled ? QStringLiteral("Enable HDR") : QStringLiteral("Disable HDR");
    if (m_v4l2Only) {
        if (!m_v4l2HdrSupported)
            return false;

        const bool success = executeCommand(description, [this, enabled]() {
            return m_v4l2.setMeetSe2HDR(enabled);
        });
        if (success) {
            if (m_currentState.hdrEnabled != enabled)
                emit meetSe2HdrChanged();
            m_currentState.hdrEnabled = enabled;
            m_cachedState.hdrEnabled = enabled;
            emit stateChanged(m_currentState);
        }
        return success;
    }

    return executeCommand(description, [this, enabled]() {
        return m_device->cameraSetWdrR(enabled ? Device::DevWdrModeDol2TO1 : Device::DevWdrModeNone);
    });
}

bool CameraController::setFOV(int fovMode)
{
    if (!m_connected || m_v4l2Only) return false;

    Device::FovType fov;
    switch (fovMode) {
        case 0: fov = Device::FovType86; break;
        case 1: fov = Device::FovType78; break;
        case 2: fov = Device::FovType65; break;
        default: return false;
    }

    return executeCommand("Set FOV", [this, fov]() {
        return m_device->cameraSetFovU(fov);
    });
}

bool CameraController::setFaceAE(bool enabled)
{
    if (!m_connected || m_v4l2Only) return false;

    return executeCommand(enabled ? "Enable Face AE" : "Disable Face AE", [this, enabled]() {
        return m_device->cameraSetFaceAER(enabled);
    });
}

bool CameraController::setFaceFocus(bool enabled)
{
    if (!m_connected || m_v4l2Only) return false;

    return executeCommand(enabled ? "Enable Face Focus" : "Disable Face Focus", [this, enabled]() {
        return m_device->cameraSetFaceFocusR(enabled);
    });
}

bool CameraController::setMeetSe2FaceFocus(bool enabled)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2FaceFocus || !m_v4l2.getAutoFocus())
        return false;
    if (!executeCommand(tr("Set Autofocus Mode"), [this, enabled]() {
        return m_v4l2.setMeetSe2FaceFocus(enabled);
    }))
        return false;

    m_currentState.meetSe2FaceFocus = enabled;
    m_cachedState.meetSe2FaceFocus = enabled;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setMeetSe2Mirror(bool mirrored)
{
    if (!m_connected || !m_v4l2Only || !m_currentState.meetSe2Mirror)
        return false;
    if (!executeCommand(tr("Set Camera Output Mirror"), [this, mirrored]() {
        return m_v4l2.setMeetSe2Mirror(mirrored);
    })) {
        return false;
    }

    m_currentState.meetSe2Mirror = mirrored;
    m_cachedState.meetSe2Mirror = mirrored;
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setFocusAbsolute(int position, bool autoFocus)
{
    if (!m_connected) return false;
    position = qBound(0, position, 100);

    bool success;
    if (m_v4l2Only) {
        m_v4l2.setAutoFocus(autoFocus);
        success = autoFocus || m_v4l2.setFocusAbsolute(position);
    } else {
        success = executeCommand("Set Focus", [this, position, autoFocus]() {
            return m_device->cameraSetFocusAbsolute(position, autoFocus);
        });
    }
    if (success) {
        m_currentState.autoFocusEnabled = autoFocus;
        m_currentState.manualFocusValue = position;
        // Keep the in-memory config current: a reconnect (minimize/restore,
        // replug) restores focus from it. Written to disk on the next save,
        // with the same value saveCurrentStateToConfig() would write.
        auto settings = m_config.getSettings();
        settings.focus = autoFocus ? -1 : position;
        m_config.setSettings(settings);
        emit stateChanged(m_currentState);
    }
    return success;
}

bool CameraController::setBrightness(int value)
{
    if (!m_connected) return false;
    if (m_currentState.brightnessAuto) return true;

    int clamped = clampToRange(value, m_brightnessRange, 0, 255);
    bool success;
    if (m_v4l2Only) {
        success = m_v4l2.setBrightness(clamped);
    } else {
        success = executeCommand("Set Brightness", [this, clamped]() {
            return m_device->cameraSetImageBrightnessR(clamped);
        });
    }
    if (success) {
        m_currentState.brightness = clamped;
        emit stateChanged(m_currentState);
    }
    return success;
}

bool CameraController::setContrast(int value)
{
    if (!m_connected) return false;
    if (m_currentState.contrastAuto) return true;

    int clamped = clampToRange(value, m_contrastRange, 0, 255);
    bool success;
    if (m_v4l2Only) {
        success = m_v4l2.setContrast(clamped);
    } else {
        success = executeCommand("Set Contrast", [this, clamped]() {
            return m_device->cameraSetImageContrastR(clamped);
        });
    }
    if (success) {
        m_currentState.contrast = clamped;
        emit stateChanged(m_currentState);
    }
    return success;
}

bool CameraController::setSaturation(int value)
{
    if (!m_connected) return false;
    if (m_currentState.saturationAuto) return true;

    int clamped = clampToRange(value, m_saturationRange, 0, 255);
    bool success;
    if (m_v4l2Only) {
        success = m_v4l2.setSaturation(clamped);
    } else {
        success = executeCommand("Set Saturation", [this, clamped]() {
            return m_device->cameraSetImageSaturationR(clamped);
        });
    }
    if (success) {
        m_currentState.saturation = clamped;
        emit stateChanged(m_currentState);
    }
    return success;
}

bool CameraController::canSetShutterTime(int exposureMode) const
{
    return m_v4l2Only && m_v4l2ShutterRange.valid &&
           (exposureMode == V4L2_EXPOSURE_MANUAL || exposureMode == V4L2_EXPOSURE_SHUTTER_PRIORITY);
}

bool CameraController::canSetGain(int exposureMode) const
{
    return m_v4l2Only && m_v4l2GainRange.valid && exposureMode == V4L2_EXPOSURE_MANUAL;
}

bool CameraController::canSetBacklightCompensation(int exposureMode) const
{
    return m_v4l2Only && m_v4l2BacklightCompensationRange.valid &&
           (exposureMode == V4L2_EXPOSURE_AUTO || exposureMode == V4L2_EXPOSURE_APERTURE_PRIORITY);
}

bool CameraController::setExposureMode(int mode)
{
    if (!m_connected || !m_v4l2Only ||
        std::find(m_v4l2ExposureModes.begin(), m_v4l2ExposureModes.end(), mode) == m_v4l2ExposureModes.end())
        return false;

    if (m_currentState.exposureMode != mode && !executeCommand(tr("Set exposure mode"), [this, mode] {
        return m_v4l2.setControl(V4L2_CID_EXPOSURE_AUTO, mode) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.exposureMode = mode;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2ExposureMode = m_currentState.exposureMode;
    m_config.setSettings(settings);
    restoreV4l2ExposureDependentSettings(settings);

    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setShutterTime(int time)
{
    if (!m_connected || !canSetShutterTime(m_currentState.exposureMode))
        return false;

    const int value = clampToControlStep(time, m_v4l2ShutterRange);
    if (m_currentState.shutterTime != value && !executeCommand(tr("Set shutter time"), [this, value] {
        return m_v4l2.setExposureAbsolute(value) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.shutterTime = value;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2ShutterTime = m_currentState.shutterTime;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setPowerLineFrequency(int frequency)
{
    if (!m_connected || !m_v4l2Only || std::find(m_v4l2PowerLineFrequencies.begin(), m_v4l2PowerLineFrequencies.end(),
                                               frequency) == m_v4l2PowerLineFrequencies.end())
        return false;

    if (m_currentState.powerLineFrequency != frequency && !executeCommand(tr("Set anti-flicker"), [this, frequency] {
        return m_v4l2.setControl(V4L2_CID_POWER_LINE_FREQUENCY, frequency) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.powerLineFrequency = frequency;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2PowerLineFrequency = m_currentState.powerLineFrequency;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setGain(int gain)
{
    if (!m_connected || !canSetGain(m_currentState.exposureMode))
        return false;

    const int value = clampToControlStep(gain, m_v4l2GainRange);
    if (m_currentState.gain != value && !executeCommand(tr("Set gain"), [this, value] {
        return m_v4l2.setControl(V4L2_CID_GAIN, value) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.gain = value;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2Gain = m_currentState.gain;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setSharpness(int sharpness)
{
    if (!m_connected || !m_v4l2Only || !m_v4l2SharpnessRange.valid)
        return false;

    const int value = clampToControlStep(sharpness, m_v4l2SharpnessRange);
    if (m_currentState.sharpness != value && !executeCommand(tr("Set sharpness"), [this, value] {
        return m_v4l2.setControl(V4L2_CID_SHARPNESS, value) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.sharpness = value;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2Sharpness = m_currentState.sharpness;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setBacklightCompensation(int compensation)
{
    if (!m_connected || !canSetBacklightCompensation(m_currentState.exposureMode))
        return false;

    const int value = clampToControlStep(compensation, m_v4l2BacklightCompensationRange);
    if (m_currentState.backlightCompensation != value && !executeCommand(tr("Set backlight compensation"), [this, value] {
        return m_v4l2.setControl(V4L2_CID_BACKLIGHT_COMPENSATION, value) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.backlightCompensation = value;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2BacklightCompensation = m_currentState.backlightCompensation;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

bool CameraController::setHue(int hue)
{
    if (!m_connected || !m_v4l2Only || !m_v4l2HueRange.valid)
        return false;

    const int value = clampToControlStep(hue, m_v4l2HueRange);
    if (m_currentState.hue != value && !executeCommand(tr("Set hue"), [this, value] {
        return m_v4l2.setControl(V4L2_CID_HUE, value) ? 0 : -EIO;
    })) {
        return false;
    }

    m_currentState.hue = value;
    updateV4l2ImageState();
    auto settings = m_config.getSettings();
    settings.v4l2Hue = m_currentState.hue;
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
    return true;
}

void CameraController::restoreV4l2ExposureDependentSettings(const Config::CameraSettings &settings)
{
    if (settings.v4l2ShutterTime && canSetShutterTime(m_currentState.exposureMode))
        setShutterTime(*settings.v4l2ShutterTime);
    if (settings.v4l2Gain && canSetGain(m_currentState.exposureMode))
        setGain(*settings.v4l2Gain);
    if (settings.v4l2BacklightCompensation && canSetBacklightCompensation(m_currentState.exposureMode))
        setBacklightCompensation(*settings.v4l2BacklightCompensation);
}

void CameraController::restoreV4l2ImageSettings()
{
    if (!m_v4l2Only)
        return;

    const auto settings = m_config.getSettings();
    if (settings.v4l2ExposureMode)
        setExposureMode(*settings.v4l2ExposureMode);
    else
        restoreV4l2ExposureDependentSettings(settings);
    if (settings.v4l2PowerLineFrequency)
        setPowerLineFrequency(*settings.v4l2PowerLineFrequency);
    if (settings.v4l2Sharpness)
        setSharpness(*settings.v4l2Sharpness);
    if (settings.v4l2Hue)
        setHue(*settings.v4l2Hue);
}

bool CameraController::setWhiteBalance(int mode)
{
    if (!m_connected) return false;

    if (mode == Config::kManualWhiteBalanceChannels) {
        const auto settings = m_config.getSettings();
        if (!hasV4l2WhiteBalanceChannels())
            return setWhiteBalanceManual(settings.whiteBalanceKelvin);

        const auto current = m_v4l2.getWhiteBalanceChannels();
        if (!current && (!settings.v4l2RedBalance || !settings.v4l2BlueBalance)) {
            emit commandFailed(tr("Read red and blue balance"), -EIO);
            return false;
        }
        const auto initial = current.value_or(V4l2Backend::WhiteBalanceChannels{});
        return setWhiteBalanceChannels({
            settings.v4l2RedBalance.value_or(initial.red),
            settings.v4l2BlueBalance.value_or(initial.blue)
        });
    }

    if (m_v4l2Only) {
        if (mode == static_cast<int>(Device::DevWhiteBalanceAuto)) {
            if (!executeCommand(tr("Set Auto White Balance"), [this]() {
                return m_v4l2.setWhiteBalanceAuto(true) ? 0 : -EIO;
            })) {
                return false;
            }
            rememberV4l2WhiteBalance(mode);
            return true;
        }
        const int kelvin = mode == static_cast<int>(Device::DevWhiteBalanceManual)
            ? m_config.getSettings().whiteBalanceKelvin : whiteBalancePresetToKelvin(mode);
        return kelvin > 0 && setV4l2WhiteBalanceKelvin(kelvin, mode);
    }

    m_lastRequestedWhiteBalance = mode;

    if (mode == static_cast<int>(Device::DevWhiteBalanceManual)) {
        m_whiteBalanceFallbackActive = false;
        m_fallbackWhiteBalanceMode = mode;
        return applyManualWhiteBalance(m_currentState.whiteBalanceKelvin, mode);
    }

    if (mode == static_cast<int>(Device::DevWhiteBalanceAuto)) {
        m_whiteBalanceFallbackActive = false;
        m_fallbackWhiteBalanceMode = mode;
        bool success = executeCommand("Set White Balance", [this]() {
            return m_device->cameraSetWhiteBalanceR(Device::DevWhiteBalanceAuto, 0);
        });
        if (success) {
            m_currentState.whiteBalance = mode;
            if (m_whiteBalanceKelvinRange.valid) {
                m_currentState.whiteBalanceKelvin = clampToRange(m_whiteBalanceKelvinRange.defaultValue, m_whiteBalanceKelvinRange, 2000, 10000);
            }
            emit stateChanged(m_currentState);
        }
        return success;
    }

    auto wbType = static_cast<Device::DevWhiteBalanceType>(mode);
    bool attemptDirect = m_supportedWhiteBalanceTypes.empty() ||
        isWhiteBalanceTypeSupported(mode);
    bool success = false;

    if (attemptDirect) {
        success = executeCommand("Set White Balance", [this, wbType]() {
            return m_device->cameraSetWhiteBalanceR(wbType, 0);
        });

        if (success) {
            Device::DevWhiteBalanceType readType;
            int32_t readParam = 0;
            if (m_device->cameraGetWhiteBalanceR(readType, readParam) == 0 && readType == wbType) {
                m_whiteBalanceFallbackActive = false;
                m_fallbackWhiteBalanceMode = mode;
                m_currentState.whiteBalance = mode;
                if (m_whiteBalanceKelvinRange.valid) {
                    m_currentState.whiteBalanceKelvin = clampToRange(readParam, m_whiteBalanceKelvinRange, 2000, 10000);
                }
                emit stateChanged(m_currentState);
                return true;
            }
        }
    }

    int kelvin = whiteBalancePresetToKelvin(mode);
    if (kelvin > 0 && m_whiteBalanceKelvinRange.valid) {
        m_whiteBalanceFallbackActive = true;
        m_fallbackWhiteBalanceMode = mode;
        return applyManualWhiteBalance(kelvin, mode);
    }

    return success;
}
bool CameraController::setWhiteBalanceManual(int kelvin)
{
    if (!m_connected) return false;

    if (m_v4l2Only)
        return setV4l2WhiteBalanceKelvin(kelvin, static_cast<int>(Device::DevWhiteBalanceManual));

    m_lastRequestedWhiteBalance = static_cast<int>(Device::DevWhiteBalanceManual);
    m_whiteBalanceFallbackActive = false;
    m_fallbackWhiteBalanceMode = static_cast<int>(Device::DevWhiteBalanceManual);
    return applyManualWhiteBalance(kelvin, static_cast<int>(Device::DevWhiteBalanceManual));
}

bool CameraController::writeV4l2ManualWhiteBalance(const QString &description, const std::function<bool()> &write)
{
    return executeCommand(description, [this, &write]() {
        const bool wasAuto = m_v4l2.getWhiteBalanceAuto();
        if (wasAuto && !m_v4l2.setWhiteBalanceAuto(false))
            return -EIO;
        if (write())
            return 0;
        if (wasAuto)
            m_v4l2.setWhiteBalanceAuto(true);
        return -EIO;
    });
}

bool CameraController::setV4l2WhiteBalanceKelvin(int kelvin, int mode)
{
    const int clamped = clampToRange(kelvin, m_whiteBalanceKelvinRange, 2000, 10000);
    if (!writeV4l2ManualWhiteBalance(tr("Set White Balance Temperature"), [this, clamped]() {
        return m_v4l2.setWhiteBalanceTemperature(clamped);
    })) {
        return false;
    }

    m_currentState.whiteBalanceKelvin = clamped;
    rememberV4l2WhiteBalance(mode);
    return true;
}

bool CameraController::setWhiteBalanceChannels(V4l2Backend::WhiteBalanceChannels channels)
{
    if (!m_connected || !hasV4l2WhiteBalanceChannels())
        return false;

    channels.red = clampToControlStep(channels.red, m_v4l2RedBalanceRange);
    channels.blue = clampToControlStep(channels.blue, m_v4l2BlueBalanceRange);
    if (!writeV4l2ManualWhiteBalance(tr("Set Red and Blue Balance"), [this, channels]() {
        return m_v4l2.setWhiteBalanceChannels(channels);
    })) {
        return false;
    }

    m_currentState.whiteBalanceChannels = m_v4l2.getWhiteBalanceChannels().value_or(channels);
    rememberV4l2WhiteBalance(Config::kManualWhiteBalanceChannels);
    return true;
}

void CameraController::rememberV4l2WhiteBalance(int mode)
{
    auto settings = m_config.getSettings();
    settings.whiteBalance = mode;
    if (mode != static_cast<int>(Device::DevWhiteBalanceAuto) && mode != Config::kManualWhiteBalanceChannels)
        settings.whiteBalanceKelvin = m_currentState.whiteBalanceKelvin;
    else if (settings.whiteBalanceKelvin > 0)
        m_currentState.whiteBalanceKelvin = settings.whiteBalanceKelvin;

    m_currentState.whiteBalance = mode;
    m_cachedState.whiteBalance = mode;
    m_cachedState.whiteBalanceKelvin = m_currentState.whiteBalanceKelvin;
    m_cachedState.whiteBalanceChannels = m_currentState.whiteBalanceChannels;

    if (mode == Config::kManualWhiteBalanceChannels && m_currentState.whiteBalanceChannels) {
        settings.v4l2RedBalance = m_currentState.whiteBalanceChannels->red;
        settings.v4l2BlueBalance = m_currentState.whiteBalanceChannels->blue;
    }
    m_config.setSettings(settings);
    emit stateChanged(m_currentState);
}

void CameraController::reapplyV4l2WhiteBalance()
{
    if (!m_connected || !m_v4l2Only)
        return;
    const auto settings = m_config.getSettings();
    if (settings.whiteBalance == static_cast<int>(Device::DevWhiteBalanceManual))
        setWhiteBalanceManual(settings.whiteBalanceKelvin);
    else
        setWhiteBalance(settings.whiteBalance);
}

bool CameraController::executeCommand(const QString &description, std::function<int32_t()> command)
{
    int32_t ret = command();
    if (ret != 0) {
        emit commandFailed(description, ret);
        return false;
    }
    return true;
}

void CameraController::updateState()
{
    if (!m_connected) return;

    // Don't update from camera during settling period
    if (isSettling()) {
        return;
    }

    auto status = m_device->cameraStatus();

    m_currentState.aiMode = status.tiny.ai_mode;
    m_currentState.aiSubMode = status.tiny.ai_sub_mode;
    m_currentState.zoomRatio = status.tiny.zoom_ratio;
    // Derive zoom float from zoom_ratio (100 = 1.0x, 200 = 2.0x)
    if (status.tiny.zoom_ratio >= 100 && status.tiny.zoom_ratio <= 200) {
        m_currentState.zoom = status.tiny.zoom_ratio / 100.0;
    } else {
        qDebug() << "CameraController: unexpected zoom_ratio" << status.tiny.zoom_ratio
                 << "— keeping previous zoom" << m_currentState.zoom;
    }
    m_currentState.hdrEnabled = status.tiny.hdr;
    m_currentState.faceAEEnabled = status.tiny.face_ae;
    m_currentState.faceFocusEnabled = status.tiny.face_auto_focus;
    m_currentState.autoFocusEnabled = status.tiny.auto_focus;
    m_currentState.manualFocusValue = status.tiny.manual_focus_value;
    m_currentState.fovMode = status.tiny.fov;
    m_currentState.devStatus = status.tiny.dev_status;
    m_currentState.autoFramingEnabled = (m_currentState.aiMode != Device::AiWorkModeNone);
    m_currentState.trackSpeedMode = status.tiny.ai_tracker_speed;
    m_currentState.audioAutoGainEnabled = status.tiny.audio_auto_gain;

    // Image controls - read current values from camera
    // Note: Preserve auto mode flags - camera doesn't have concept of "auto" for these
    bool preservedBrightnessAuto = m_currentState.brightnessAuto;
    bool preservedContrastAuto = m_currentState.contrastAuto;
    bool preservedSaturationAuto = m_currentState.saturationAuto;

    int32_t brightness, contrast, saturation;
    Device::DevWhiteBalanceType wbType;
    int32_t wbParam;

    if (m_device->cameraGetImageBrightnessR(brightness) == 0) {
        m_currentState.brightness = clampToRange(brightness, m_brightnessRange, 0, 255);
    }
    if (m_device->cameraGetImageContrastR(contrast) == 0) {
        m_currentState.contrast = clampToRange(contrast, m_contrastRange, 0, 255);
    }
    if (m_device->cameraGetImageSaturationR(saturation) == 0) {
        m_currentState.saturation = clampToRange(saturation, m_saturationRange, 0, 255);
    }
    if (m_device->cameraGetWhiteBalanceR(wbType, wbParam) == 0) {
        m_currentState.whiteBalance = static_cast<int>(wbType);
        if (wbType == Device::DevWhiteBalanceManual) {
            m_currentState.whiteBalanceKelvin = clampToRange(wbParam, m_whiteBalanceKelvinRange, 2000, 10000);
        } else if (m_whiteBalanceKelvinRange.valid) {
            m_currentState.whiteBalanceKelvin = clampToRange(m_whiteBalanceKelvinRange.defaultValue, m_whiteBalanceKelvinRange, 2000, 10000);
        }
    }

    // Restore auto mode flags (not stored in camera)
    m_currentState.brightnessAuto = preservedBrightnessAuto;
    m_currentState.contrastAuto = preservedContrastAuto;
    m_currentState.saturationAuto = preservedSaturationAuto;

    if (m_whiteBalanceFallbackActive) {
        m_currentState.whiteBalance = m_fallbackWhiteBalanceMode;
    } else {
        m_lastRequestedWhiteBalance = m_currentState.whiteBalance;
    }

    emit stateChanged(m_currentState);
}

void CameraController::beginSettling(int durationMs)
{
    // Cache the current intended state
    m_cachedState = m_currentState;
    m_settlingTimer->start(durationMs);
}

bool CameraController::loadConfig(std::vector<Config::ValidationError> &errors)
{
    return m_config.load(errors);
}

bool CameraController::saveConfig()
{
    // Update config with current camera state before saving
    saveCurrentStateToConfig();
    return m_config.save();
}

void CameraController::applyConfigToCamera()
{
    if (!m_connected) return;

    auto settings = m_config.getSettings();

    // Initialize auto mode flags from config
    m_currentState.brightnessAuto = settings.brightnessAuto;
    m_currentState.contrastAuto = settings.contrastAuto;
    m_currentState.saturationAuto = settings.saturationAuto;

    // Apply all settings to the camera
    applyAutoFraming(settings.faceTracking, settings.meetSe2FramingMode);
    setHDR(settings.hdr);
    setFOV(settings.fov);
    setFaceAE(settings.faceAE);
    setFaceFocus(settings.faceFocus);
    setZoom(settings.zoom);
    setPanTilt(settings.pan, settings.tilt);
    if (settings.focus >= 0) {
        setFocusAbsolute(settings.focus, false);
    } else {
        setFocusAbsolute(0, true);
    }

    if (isTiny2Family()) {
        setAiMode(settings.aiMode, settings.aiSubMode);
        setAutoZoom(settings.autoZoom);
        setTrackSpeed(settings.trackSpeed);
        setAudioAutoGain(settings.audioAutoGain);
    }

    // Image controls
    setBrightness(settings.brightness);
    setContrast(settings.contrast);
    setSaturation(settings.saturation);
    if (settings.whiteBalance == static_cast<int>(Device::DevWhiteBalanceManual)) {
        setWhiteBalanceManual(settings.whiteBalanceKelvin);
    } else {
        setWhiteBalance(settings.whiteBalance);
    }
    restoreV4l2ImageSettings();

    emit configLoaded();
}

void CameraController::applyCurrentStateToCamera(const CameraState &uiState)
{
    if (!m_connected) return;

    // Update current state with UI state (including auto mode flags)
    m_currentState.brightnessAuto = uiState.brightnessAuto;
    m_currentState.contrastAuto = uiState.contrastAuto;
    m_currentState.saturationAuto = uiState.saturationAuto;

    // Cache the intended state
    m_cachedState = uiState;

    // Begin settling period - block status updates while the camera catches
    // up. The Meet 2 reports some changes (focus mode) 2-3 s late.
    beginSettling(3500);

    // Apply the current UI state to camera (respects user changes)
    const bool framingOn = applyAutoFraming(uiState.autoFramingEnabled, uiState.meetSe2FramingMode)
                           && uiState.autoFramingEnabled;

    // Focus is not part of the UI state, so restore it from config.
    // SDK auto-framing switches to auto focus. V4L2 framing leaves focus alone.
    if (!framingOn || m_v4l2Only) {
        int focus = m_config.getSettings().focus;
        if (focus >= 0) {
            setFocusAbsolute(focus, false);
        } else {
            setFocusAbsolute(m_currentState.manualFocusValue, true);
        }
    }
    if (isTiny2Family()) {
        setAiMode(uiState.aiMode, uiState.aiSubMode);
        setAutoZoom(uiState.autoZoomEnabled);
        setTrackSpeed(uiState.trackSpeedMode);
        setAudioAutoGain(uiState.audioAutoGainEnabled);
    }
    setHDR(uiState.hdrEnabled);
    setFOV(uiState.fovMode);
    setFaceAE(uiState.faceAEEnabled);
    setFaceFocus(uiState.faceFocusEnabled);
    setZoom(uiState.zoom);
    setPanTilt(uiState.pan, uiState.tilt);

    // Image controls
    setBrightness(uiState.brightness);
    setContrast(uiState.contrast);
    setSaturation(uiState.saturation);
    if (m_v4l2Only) {
        reapplyV4l2WhiteBalance();
    } else if (uiState.whiteBalance == static_cast<int>(Device::DevWhiteBalanceManual)) {
        setWhiteBalanceManual(uiState.whiteBalanceKelvin);
    } else {
        setWhiteBalance(uiState.whiteBalance);
    }
    restoreV4l2ImageSettings();
}

void CameraController::saveCurrentStateToConfig()
{
    // Get current settings to preserve app settings (like startMinimized)
    Config::CameraSettings settings = m_config.getSettings();

    // Update only camera-related settings from current state
    settings.faceTracking = m_currentState.autoFramingEnabled;
    if (hasV4l2AutoFraming())
        settings.meetSe2FramingMode = m_currentState.meetSe2FramingMode;
    settings.hdr = m_currentState.hdrEnabled;
    settings.fov = m_currentState.fovMode;
    settings.faceAE = m_currentState.faceAEEnabled;
    settings.faceFocus = m_currentState.faceFocusEnabled;
    settings.zoom = qBound(1.0, m_currentState.zoom, 2.0);
    settings.pan = qBound(-1.0, m_currentState.pan, 1.0);
    settings.tilt = qBound(-1.0, m_currentState.tilt, 1.0);
    settings.aiMode = m_currentState.aiMode;
    settings.aiSubMode = m_currentState.aiSubMode;
    settings.autoZoom = m_currentState.autoZoomEnabled;
    settings.trackSpeed = m_currentState.trackSpeedMode;
    settings.audioAutoGain = m_currentState.audioAutoGainEnabled;

    // Image controls
    settings.brightnessAuto = m_currentState.brightnessAuto;
    settings.brightness = m_currentState.brightness;
    settings.contrastAuto = m_currentState.contrastAuto;
    settings.contrast = m_currentState.contrast;
    settings.saturationAuto = m_currentState.saturationAuto;
    settings.saturation = m_currentState.saturation;
    settings.whiteBalance = m_currentState.whiteBalance;
    if (!m_v4l2Only || (settings.whiteBalance != static_cast<int>(Device::DevWhiteBalanceAuto) &&
                       settings.whiteBalance != Config::kManualWhiteBalanceChannels))
        settings.whiteBalanceKelvin = m_currentState.whiteBalanceKelvin;
    settings.focus = m_currentState.autoFocusEnabled ? -1 : m_currentState.manualFocusValue;

    m_config.setSettings(settings);
}

bool CameraController::hasGimbal() const
{
    switch (m_cameraInfo.productType) {
    case ObsbotProdTiny:
    case ObsbotProdTiny4k:
    case ObsbotProdTiny2:
    case ObsbotProdTiny2Lite:
    case ObsbotProdTinySE:
    case ObsbotProdTiny3:
    case ObsbotProdTiny3Lite:
    case ObsbotProdTailAir:
    case ObsbotProdTail2:
    case ObsbotProdTail2S:
        return true;
    default:
        return false;  // Meet family, unknown models, V4L2-only
    }
}

bool CameraController::isTiny2Family() const
{
    return m_cameraInfo.productType == ObsbotProdTiny2 ||
           m_cameraInfo.productType == ObsbotProdTiny2Lite ||
           m_cameraInfo.productType == ObsbotProdTinySE;
}

void CameraController::refreshControlRanges()
{
    if (!m_device) {
        resetControlRanges();
        return;
    }

    auto fetchRange = [this](int32_t (Device::*getter)(Device::UvcParamRange &), ParamRange &target) {
        Device::UvcParamRange sdkRange{};
        if ((m_device.get()->*getter)(sdkRange) == 0) {
            target.min = sdkRange.min_;
            target.max = sdkRange.max_;
            target.step = sdkRange.step_ == 0 ? 1 : sdkRange.step_;
            target.defaultValue = sdkRange.default_;
            target.valid = true;
        } else {
            target = {};
        }
    };

    fetchRange(&Device::cameraGetRangeImageBrightnessR, m_brightnessRange);
    fetchRange(&Device::cameraGetRangeImageContrastR, m_contrastRange);
    fetchRange(&Device::cameraGetRangeImageSaturationR, m_saturationRange);
    fetchRange(&Device::cameraGetRangeWhiteBalanceR, m_whiteBalanceKelvinRange);

    m_supportedWhiteBalanceTypes.clear();
    std::vector<int32_t> wbList;
    int32_t wbMin = 0;
    int32_t wbMax = 0;
    if (m_device->cameraGetWhiteBalanceListR(wbList, wbMin, wbMax) == 0) {
        m_supportedWhiteBalanceTypes.assign(wbList.begin(), wbList.end());
    }

    if (m_whiteBalanceKelvinRange.valid) {
        int clampedCurrent = clampToRange(
            m_currentState.whiteBalanceKelvin == 0 ? m_whiteBalanceKelvinRange.defaultValue : m_currentState.whiteBalanceKelvin,
            m_whiteBalanceKelvinRange, 2000, 10000);
        m_currentState.whiteBalanceKelvin = clampedCurrent;
        m_cachedState.whiteBalanceKelvin = clampToRange(
            m_cachedState.whiteBalanceKelvin == 0 ? m_whiteBalanceKelvinRange.defaultValue : m_cachedState.whiteBalanceKelvin,
            m_whiteBalanceKelvinRange, 2000, 10000);
    }
}

void CameraController::resetControlRanges()
{
    m_brightnessRange = {};
    m_contrastRange = {};
    m_saturationRange = {};
    m_whiteBalanceKelvinRange = {};
    m_v4l2RedBalanceRange = {};
    m_v4l2BlueBalanceRange = {};
    m_currentState.whiteBalanceChannels.reset();
    m_supportedWhiteBalanceTypes.clear();
    m_v4l2ExposureModes.clear();
    m_v4l2PowerLineFrequencies.clear();
    m_v4l2ShutterRange = {};
    m_v4l2GainRange = {};
    m_v4l2SharpnessRange = {};
    m_v4l2BacklightCompensationRange = {};
    m_v4l2HueRange = {};
    m_currentState.exposureMode = -1;
    m_currentState.shutterTime = -1;
    m_currentState.powerLineFrequency = -1;
    m_currentState.gain = -1;
    m_currentState.sharpness = -1;
    m_currentState.backlightCompensation = -1;
    m_currentState.hue.reset();
    m_whiteBalanceFallbackActive = false;
    m_fallbackWhiteBalanceMode = static_cast<int>(Device::DevWhiteBalanceAuto);
}

int CameraController::clampToRange(int value, const ParamRange &range, int fallbackMin, int fallbackMax) const
{
    if (range.valid && range.min <= range.max) {
        return std::clamp(value, range.min, range.max);
    }
    return std::clamp(value, fallbackMin, fallbackMax);
}

int CameraController::whiteBalancePresetToKelvin(int mode) const
{
    switch (mode) {
    case static_cast<int>(Device::DevWhiteBalanceDaylight):
        return 5500;
    case static_cast<int>(Device::DevWhiteBalanceFluorescent):
        return 4200;
    case static_cast<int>(Device::DevWhiteBalanceTungsten):
        return 3200;
    case static_cast<int>(Device::DevWhiteBalanceFlash):
        return 6000;
    case static_cast<int>(Device::DevWhiteBalanceFine):
        return 5000;
    case static_cast<int>(Device::DevWhiteBalanceCloudy):
        return 6500;
    case static_cast<int>(Device::DevWhiteBalanceShade):
        return 7500;
    case static_cast<int>(Device::DevWhiteBalanceDayLightFluorescent):
        return 5000;
    case static_cast<int>(Device::DevWhiteBalanceDayWhiteFluorescent):
        return 4500;
    case static_cast<int>(Device::DevWhiteBalanceCoolWhiteFluorescent):
        return 4000;
    case static_cast<int>(Device::DevWhiteBalanceWhiteFluorescent):
        return 3600;
    case static_cast<int>(Device::DevWhiteBalanceWarmWhiteFluorescent):
        return 3000;
    case static_cast<int>(Device::DevWhiteBalanceStandardLightA):
        return 2850;
    case static_cast<int>(Device::DevWhiteBalanceStandardLightB):
        return 3200;
    case static_cast<int>(Device::DevWhiteBalanceStandardLightC):
        return 6500;
    case static_cast<int>(Device::DevWhiteBalance55):
        return 5500;
    case static_cast<int>(Device::DevWhiteBalance65):
        return 6500;
    case static_cast<int>(Device::DevWhiteBalanceD75):
        return 7500;
    case static_cast<int>(Device::DevWhiteBalanceD50):
        return 5000;
    case static_cast<int>(Device::DevWhiteBalanceIsoStudioTungsten):
        return 3200;
    default:
        return 0;
    }
}

bool CameraController::applyManualWhiteBalance(int kelvin, int displayMode)
{
    int clamped = clampToRange(kelvin, m_whiteBalanceKelvinRange, 2000, 10000);
    bool success = executeCommand("Set White Balance (Manual)", [this, clamped]() {
        return m_device->cameraSetWhiteBalanceR(Device::DevWhiteBalanceManual, clamped);
    });

    if (success) {
        m_lastRequestedWhiteBalance = displayMode;
        m_currentState.whiteBalance = displayMode;
        m_currentState.whiteBalanceKelvin = clamped;
        emit stateChanged(m_currentState);
    }

    return success;
}

bool CameraController::isWhiteBalanceTypeSupported(int mode) const
{
    if (mode == static_cast<int>(Device::DevWhiteBalanceAuto) ||
        mode == static_cast<int>(Device::DevWhiteBalanceManual)) {
        return true;
    }

    if (m_supportedWhiteBalanceTypes.empty()) {
        return false;
    }

    return std::find(m_supportedWhiteBalanceTypes.begin(), m_supportedWhiteBalanceTypes.end(), mode)
        != m_supportedWhiteBalanceTypes.end();
}
