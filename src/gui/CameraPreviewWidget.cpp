#include "CameraPreviewWidget.h"

#include "FilterPreviewWidget.h"
#include "MeetSe2Preview.h"
#include "V4l2Backend.h"
#include "VirtualCameraStreamer.h"

#include <QCamera>
#include <QCameraDevice>
#include <QCameraFormat>
#include <QComboBox>
#include <QLabel>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QFileInfo>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStringList>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVBoxLayout>
#include <QHBoxLayout>

#include <QtGlobal>
#include <QVideoFrameFormat>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {

QString formatIdFor(const QCameraFormat &format)
{
    if (format.isNull()) {
        return QString();
    }

    const QSize resolution = format.resolution();
    if (!resolution.isValid()) {
        return QString();
    }

    const int fps = static_cast<int>(std::round(format.maxFrameRate()));
    return QStringLiteral("%1x%2@%3")
        .arg(resolution.width())
        .arg(resolution.height())
        .arg(fps);
}

QString describeFormat(const QCameraFormat &format)
{
    if (format.isNull()) {
        return QStringLiteral("Unknown");
    }

    const QSize resolution = format.resolution();
    const int fps = static_cast<int>(std::round(format.maxFrameRate()));
    return QStringLiteral("%1 × %2 @ %3 fps")
        .arg(resolution.width())
        .arg(resolution.height())
        .arg(fps);
}

} // namespace

CameraPreviewWidget::CameraPreviewWidget(QWidget *parent)
    : QWidget(parent)
    , m_camera(nullptr)
    , m_captureSession(nullptr)
    , m_videoSink(nullptr)
    , m_filterPreviewWidget(nullptr)
    , m_formatCombo(nullptr)
    , m_statusLabel(nullptr)
    , m_rotationLockButton(nullptr)
    , m_controlRow(nullptr)
    , m_virtualCameraStreamer(nullptr)
    , m_selectedFormatId(QStringLiteral("auto"))
    , m_directPreviewTimer(new QTimer(this))
    , m_previewEnabled(false)
    , m_isApplyingFormat(false)
{
    setupUI();
    m_deferredPreviewStart.setSingleShot(true);
    connect(&m_deferredPreviewStart, &QTimer::timeout, this, &CameraPreviewWidget::startPreview);
    m_directPreviewTimer->setTimerType(Qt::PreciseTimer);
    connect(m_directPreviewTimer, &QTimer::timeout, this, &CameraPreviewWidget::pollDirectPreview);
}

CameraPreviewWidget::~CameraPreviewWidget()
{
    // Disconnect all signals from FilterPreviewWidget before stopping,
    // otherwise processedFrameReady can fire into our partially-destroyed lambda
    if (m_filterPreviewWidget) {
        m_filterPreviewWidget->disconnect(this);
    }
    stopPreview();
}

void CameraPreviewWidget::setupUI()
{
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    m_controlRow = new QWidget(this);
    m_controlRow->setObjectName("controlRow");
    QHBoxLayout *controlLayout = new QHBoxLayout(m_controlRow);
    controlLayout->setContentsMargins(0, 0, 0, 0);
    controlLayout->setSpacing(8);

    QLabel *formatLabel = new QLabel(tr("Preview Quality:"), this);
    formatLabel->setStyleSheet("font-size: 11px;");

    m_formatCombo = new QComboBox(this);
    m_formatCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_formatCombo->addItem(tr("Auto"), QStringLiteral("auto"));
    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CameraPreviewWidget::onFormatSelectionChanged);

    controlLayout->addWidget(formatLabel);
    controlLayout->addWidget(m_formatCombo, 1);
    layout->addWidget(m_controlRow);

    m_statusLabel = new QLabel(tr("Preview disabled"), this);
    m_statusLabel->setStyleSheet("color: palette(mid); font-size: 11px;");
    auto *statusLayout = new QHBoxLayout();
    statusLayout->addWidget(m_statusLabel, 1);
    m_rotationLockButton = new QPushButton(tr("Lock rotation"), this);
    m_rotationLockButton->setCheckable(true);
    m_rotationLockButton->setToolTip(tr("Keep the current image orientation when the camera turns."));
    m_rotationLockButton->hide();
    connect(m_rotationLockButton, &QPushButton::toggled, this, [this](bool locked) {
        m_rotationLockButton->setText(locked ? tr("Unlock rotation") : tr("Lock rotation"));
        if (!locked)
            m_filterPreviewWidget->setFrameRotation(m_detectedRotation);
    });
    statusLayout->addWidget(m_rotationLockButton);
    layout->addLayout(statusLayout);

    m_filterPreviewWidget = new FilterPreviewWidget(this);
    m_filterPreviewWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_filterPreviewWidget, 1);

    connect(m_filterPreviewWidget, &FilterPreviewWidget::processedFrameReady,
            this, [this](const QImage &image) {
                if (m_virtualCameraStreamer) {
                    m_virtualCameraStreamer->onProcessedFrameReady(image);
                }
            });
}

bool CameraPreviewWidget::isPreviewEnabled() const
{
    return m_previewEnabled;
}

bool CameraPreviewWidget::isHighFrameRatePreviewActive() const
{
    return m_previewEnabled && !m_meetSe2HighResolutionMode && MeetSe2Preview::findMode(m_selectedFormatId);
}

void CameraPreviewWidget::setCameraDeviceId(const QString &deviceId)
{
    if (m_requestedDeviceId == deviceId) {
        return;
    }

    m_requestedDeviceId = deviceId;

    if (m_previewEnabled) {
        stopPreview();
        startPreview();
    }
}

void CameraPreviewWidget::waitForMeetSe2HdrChange()
{
    m_hdrSettleDeadline = QDeadlineTimer(3000);
}

void CameraPreviewWidget::enablePreview(bool enabled)
{
    if (!enabled)
        m_deferredPreviewStart.stop();
    if (enabled == m_previewEnabled) {
        return;
    }

    if (enabled) {
        startPreview();
    } else {
        stopPreview();
    }
}

void CameraPreviewWidget::setPreferredFormatId(const QString &formatId)
{
    const QString requestedId = formatId.isEmpty() ? QStringLiteral("auto") : formatId;

    m_selectedFormatId = requestedId;
    if (!m_formatCombo) {
        return;
    }

    QSignalBlocker blocker(m_formatCombo);
    int index = m_formatCombo->findData(requestedId);
    if (index >= 0)
        m_formatCombo->setCurrentIndex(index);
}

void CameraPreviewWidget::setControlsVisible(bool visible)
{
    if (m_controlRow) {
        m_controlRow->setVisible(visible);
    }
}

void CameraPreviewWidget::setVirtualCameraStreamer(VirtualCameraStreamer *streamer)
{
    if (m_virtualCameraStreamer == streamer) {
        return;
    }

    m_virtualCameraStreamer = streamer;
}

void CameraPreviewWidget::setVideoEffects(const FilterPreviewWidget::VideoEffectsSettings &settings)
{
    if (!m_filterPreviewWidget) {
        return;
    }
    m_filterPreviewWidget->setVideoEffects(settings);
}

FilterPreviewWidget::VideoEffectsSettings CameraPreviewWidget::videoEffects() const
{
    if (!m_filterPreviewWidget) {
        return FilterPreviewWidget::VideoEffectsSettings::defaults();
    }
    return m_filterPreviewWidget->videoEffects();
}

void CameraPreviewWidget::setRotationLockAvailable(bool available)
{
    m_rotationLockButton->setVisible(available);
    if (!available) {
        const QSignalBlocker blocker(m_rotationLockButton);
        m_rotationLockButton->setChecked(false);
        m_rotationLockButton->setText(tr("Lock rotation"));
        setFrameRotation(0);
    }
}

void CameraPreviewWidget::setFrameRotation(int degrees)
{
    m_detectedRotation = degrees;
    if (!m_rotationLockButton->isChecked())
        m_filterPreviewWidget->setFrameRotation(degrees);
}

void CameraPreviewWidget::captureSnapshot()
{
    if (!m_previewEnabled || !m_filterPreviewWidget) {
        return;
    }

    // Cancel any pending snapshot before arming a new one
    disconnect(m_snapshotConnection);

    m_snapshotConnection = connect(m_filterPreviewWidget, &FilterPreviewWidget::processedFrameReady,
                    this, [this](const QImage &image) {
                        disconnect(m_snapshotConnection);
                        emit snapshotCaptured(image);
                    });
}

void CameraPreviewWidget::startPreview()
{
    if (m_previewEnabled) {
        return;
    }

    if (!m_hdrSettleDeadline.hasExpired()) {
        updateStatus(tr("Waiting for the HDR change to finish…"));
        m_deferredPreviewStart.start(static_cast<int>(m_hdrSettleDeadline.remainingTime()) + 1);
        return;
    }
    stopPreview();

    const QCameraDevice device = resolveCameraDevice();
    if (device.isNull()) {
        const QString message = tr("No compatible camera detected");
        emit previewFailed(message);
        updateStatus(message);
        return;
    }
    refreshFormatOptions(device);
    const auto *mode = MeetSe2Preview::findMode(m_selectedFormatId);
    if (mode && !m_meetSe2HighResolutionMode && !m_directUsbAddress.isEmpty() && findFormatById(m_selectedFormatId).isNull()) {
        m_directPreview = std::make_unique<MeetSe2Preview>(QString::fromUtf8(device.id()), m_directUsbAddress, *mode);
        if (m_virtualCameraStreamer)
            m_virtualCameraStreamer->setFrameRate(mode->fps);
        m_directPreviewTimer->setInterval(1000 / mode->fps);
        updateStatus(tr("Opening USB preview..."));
        m_previewEnabled = true;
        m_directPreview->start();
        m_directPreviewTimer->start();
        emit previewStateChanged(true);
        return;
    }

    initializeCamera(device);
    applySelectedFormat();
    updateStatus(tr("Opening camera..."));

    m_camera->start();
    if (m_camera->error() != QCamera::NoError) {
        const QString errorString = m_camera->errorString();
        stopPreview();
        emit previewFailed(errorString);
        updateStatus(tr("Failed to start: %1").arg(errorString));
        return;
    }

    m_previewEnabled = true;
    emit previewStateChanged(true);
}

void CameraPreviewWidget::stopPreview()
{
    m_deferredPreviewStart.stop();
    disconnect(m_snapshotConnection);

    m_directPreviewTimer->stop();
    if (m_directPreview) {
        m_directPreview->requestInterruption();
        m_directPreview->wait();
        m_directPreview.reset();
    }
    m_directPreviewStarted = false;

    if (m_videoSink) {
        disconnect(m_videoSink, nullptr, this, nullptr);
        delete m_videoSink;
        m_videoSink = nullptr;
    }

    if (m_camera) {
        disconnect(m_camera, nullptr, this, nullptr);
        m_camera->stop();
    }

    if (m_captureSession) {
        m_captureSession->setCamera(nullptr);
        m_captureSession->setVideoOutput(nullptr);
        delete m_captureSession;
        m_captureSession = nullptr;
    }

    if (m_camera) {
        delete m_camera;
        m_camera = nullptr;
    }

    if (m_previewEnabled) {
        m_previewEnabled = false;
        emit previewStateChanged(false);
    }

    updateStatus(tr("Preview disabled"));
}

void CameraPreviewWidget::initializeCamera(const QCameraDevice &device)
{
    m_camera = new QCamera(device, this);
    connect(m_camera, &QCamera::errorOccurred,
            this, &CameraPreviewWidget::onCameraError);
    connect(m_camera, &QCamera::activeChanged,
            this, &CameraPreviewWidget::onCameraActiveChanged);

    m_captureSession = new QMediaCaptureSession(this);
    m_captureSession->setCamera(m_camera);

    m_videoSink = new QVideoSink(this);
    connect(m_videoSink, &QVideoSink::videoFrameChanged,
            this, &CameraPreviewWidget::handleIncomingFrame);

    m_captureSession->setVideoOutput(m_videoSink);
}

void CameraPreviewWidget::pollDirectPreview()
{
    if (m_directPreview->isFinished()) {
        m_directPreview->wait();
        const QString error = m_directPreview->errorString();
        stopPreview();
        // Keep the standard preview available when the USB mode fails.
        setPreferredFormatId(QStringLiteral("auto"));
        emit preferredFormatChanged(m_selectedFormatId);
        updateStatus(error);
        emit previewFailed(error);
        return;
    }

    QImage image = m_directPreview->takeFrame();
    if (image.isNull())
        return;

    updateAspectRatio(image.size());
    m_filterPreviewWidget->updateImage(std::move(image));
    if (!m_directPreviewStarted) {
        m_directPreviewStarted = true;
        updateStatus(tr("Preview running (%1, USB)").arg(m_selectedFormatId));
        emit previewStarted();
    }
}

void CameraPreviewWidget::handleIncomingFrame(const QVideoFrame &frame)
{
    if (!m_filterPreviewWidget) {
        return;
    }

    m_filterPreviewWidget->updateVideoFrame(frame);

    if (frame.isValid())
        updateAspectRatio(frame.size());
}

void CameraPreviewWidget::applySelectedFormat()
{
    if (!m_camera) {
        return;
    }

    QCameraFormat format = findFormatById(m_selectedFormatId);
    if (format.isNull()) {
        QCameraFormat fallback = chooseDefaultFormat();
        if (!fallback.isNull()) {
            const QString fallbackId = formatIdFor(fallback);
            if (!fallbackId.isEmpty() && fallbackId != m_selectedFormatId) {
                m_selectedFormatId = fallbackId;
                setPreferredFormatId(fallbackId);
                emit preferredFormatChanged(m_selectedFormatId);
            }
            format = fallback;
        }
    }

    if (m_virtualCameraStreamer)
        m_virtualCameraStreamer->setFrameRate(format.isNull() ? m_camera->cameraFormat().maxFrameRate() : format.maxFrameRate());
    if (!format.isNull()) {
        m_isApplyingFormat = true;
        m_camera->setCameraFormat(format);
        m_isApplyingFormat = false;
        updateAspectRatioFromFormat(format);
    } else {
        updateAspectRatioFromFormat(m_camera->cameraFormat());
    }
}

void CameraPreviewWidget::onCameraError(QCamera::Error error)
{
    if (error == QCamera::NoError || !m_camera) {
        return;
    }

    const QString errorString = m_camera->errorString();
    emit previewFailed(errorString.isEmpty() ? tr("Unknown camera error") : errorString);

    stopPreview();
    updateStatus(tr("Camera error: %1").arg(errorString));
}

void CameraPreviewWidget::onCameraActiveChanged(bool active)
{
    if (!m_camera) {
        return;
    }

    if (active) {
        updateStatus(tr("Preview running (%1)")
                         .arg(describeFormat(m_camera->cameraFormat())));
        emit previewStarted();
        updateAspectRatioFromFormat(m_camera->cameraFormat());
    } else if (m_previewEnabled) {
        updateStatus(tr("Preview paused"));
    }
}

void CameraPreviewWidget::onFormatSelectionChanged(int index)
{
    if (!m_formatCombo || index < 0) {
        return;
    }

    if (m_isApplyingFormat) {
        return;
    }

    QString id = m_formatCombo->itemData(index).toString();

    if (id == m_selectedFormatId) {
        return;
    }

    m_selectedFormatId = id;
    emit preferredFormatChanged(m_selectedFormatId);

    if (m_previewEnabled) {
        stopPreview();
        startPreview();
    }
}

QCameraFormat CameraPreviewWidget::findFormatById(const QString &id) const
{
    if (id.isEmpty()) {
        return QCameraFormat();
    }

    for (const QCameraFormat &format : m_availableFormats) {
        if (formatIdFor(format) == id) {
            return format;
        }
    }
    return QCameraFormat();
}

QCameraDevice CameraPreviewWidget::resolveCameraDevice() const
{
    const QList<QCameraDevice> cameras = QMediaDevices::videoInputs();
    if (cameras.isEmpty()) {
        return QCameraDevice();
    }

    if (!m_requestedDeviceId.isEmpty()) {
        const QString path = QFileInfo(m_requestedDeviceId).canonicalFilePath();
        for (const QCameraDevice &device : cameras) {
            const QString id = QString::fromUtf8(device.id());
            if (id == m_requestedDeviceId || (!path.isEmpty() && QFileInfo(id).canonicalFilePath() == path) ||
                (!m_requestedDeviceId.startsWith('/') && device.description().contains(m_requestedDeviceId, Qt::CaseInsensitive)))
                return device;
        }
        return {};
    }

    for (const QCameraDevice &device : cameras) {
        if (device.description().contains(QStringLiteral("OBSBOT"), Qt::CaseInsensitive) ||
            device.description().contains(QStringLiteral("Meet"), Qt::CaseInsensitive)) {
            return device;
        }
    }

    return cameras.first();
}

void CameraPreviewWidget::refreshFormatOptions(const QCameraDevice &device)
{
    if (!m_formatCombo) {
        return;
    }

    QList<QCameraFormat> mjpegFormats;
    QList<QCameraFormat> otherFormats;
    const QList<QCameraFormat> formats = device.videoFormats();

    for (const QCameraFormat &format : formats) {
        if (isJpegFormat(format)) {
            mjpegFormats.append(format);
        } else {
            otherFormats.append(format);
        }
    }

    m_availableFormats = !mjpegFormats.isEmpty() ? mjpegFormats : otherFormats;

    std::sort(m_availableFormats.begin(), m_availableFormats.end(),
              [](const QCameraFormat &a, const QCameraFormat &b) {
                  const QSize aSize = a.resolution();
                  const QSize bSize = b.resolution();
                  const int aPixels = aSize.width() * aSize.height();
                  const int bPixels = bSize.width() * bSize.height();
                  if (aPixels == bPixels) {
                      return a.maxFrameRate() > b.maxFrameRate();
                  }
                  return aPixels > bPixels;
              });

    QSignalBlocker blocker(m_formatCombo);
    m_formatCombo->clear();
    m_directUsbAddress = QString::fromStdString(V4l2Backend::meetSe2UsbAddress(device.id().toStdString()));

    const QString previousSelection = m_selectedFormatId;
    bool updatedSelection = false;

    QStringList seen;
    for (const QCameraFormat &format : m_availableFormats) {
        const QString id = formatIdFor(format);
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.append(id);

        QString label = describeFormat(format);
        if (isJpegFormat(format)) {
            label += tr(" (MJPEG)");
        }
        m_formatCombo->addItem(label, id);
    }
    if (!m_directUsbAddress.isEmpty() && !m_meetSe2HighResolutionMode) {
        for (const auto &mode : MeetSe2Preview::modes) {
            if (!seen.contains(mode.id()))
                m_formatCombo->addItem(tr("%1 × %2 @ %3 fps (USB)").arg(mode.size.width())
                                       .arg(mode.size.height()).arg(mode.fps), mode.id());
        }
    }

    int index = -1;
    if (!m_selectedFormatId.isEmpty()) {
        index = m_formatCombo->findData(m_selectedFormatId);
    }
    if (index < 0) {
        const QCameraFormat defaultFormat = chooseDefaultFormat();
        const QString defaultId = formatIdFor(defaultFormat);
        if (!defaultId.isEmpty()) {
            index = m_formatCombo->findData(defaultId);
            if (index >= 0) {
                m_selectedFormatId = defaultId;
                updatedSelection = (previousSelection != m_selectedFormatId);
            }
        }
    }
    if (index < 0 && m_formatCombo->count() > 0) {
        index = 0;
        m_selectedFormatId = m_formatCombo->itemData(index).toString();
        updatedSelection = (previousSelection != m_selectedFormatId);
    }
    if (index >= 0) {
        m_formatCombo->setCurrentIndex(index);
    }

    if (updatedSelection) {
        emit preferredFormatChanged(m_selectedFormatId);
    }
}

void CameraPreviewWidget::updateAspectRatioFromFormat(const QCameraFormat &format)
{
    const QSize resolution = format.resolution();
    updateAspectRatio(resolution.isEmpty() ? QSize(16, 9) : resolution);
}

void CameraPreviewWidget::updateAspectRatio(const QSize &sourceSize)
{
    const QSize outputSize = m_filterPreviewWidget->rotatedFrameSize(sourceSize);
    if (!outputSize.isEmpty())
        emit aspectRatioChanged(static_cast<double>(outputSize.width()) / outputSize.height());
}

void CameraPreviewWidget::updateStatus(const QString &message)
{
    if (m_statusLabel) {
        m_statusLabel->setText(message);
    }
}

QCameraFormat CameraPreviewWidget::selectBestFallbackFormat() const
{
    for (const QCameraFormat &format : m_availableFormats) {
        if (format.isNull()) {
            continue;
        }
        return format;
    }

    if (!m_availableFormats.isEmpty()) {
        return m_availableFormats.first();
    }

    return QCameraFormat();
}

QCameraFormat CameraPreviewWidget::chooseDefaultFormat() const
{
    QCameraFormat best;
    int bestArea = std::numeric_limits<int>::max();

    for (const QCameraFormat &format : m_availableFormats) {
        const QSize res = format.resolution();
        if (!res.isValid()) {
            continue;
        }

        const int area = res.width() * res.height();
        if (res.width() >= 1920 && res.height() >= 1080) {
            if (area < bestArea) {
                best = format;
                bestArea = area;
            }
            if (res.width() == 1920 && res.height() == 1080) {
                return format;
            }
        }
    }

    if (!best.isNull()) {
        return best;
    }

    return selectBestFallbackFormat();
}

bool CameraPreviewWidget::isJpegFormat(const QCameraFormat &format) const
{
    return format.pixelFormat() == QVideoFrameFormat::Format_Jpeg;
}
