#include "CameraSettingsWidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QBuffer>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageReader>
#include <QImageWriter>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <algorithm>

CameraSettingsWidget::CameraSettingsWidget(CameraController *controller, QWidget *parent)
    : QWidget(parent)
    , m_controller(controller)
    , m_userInitiated(false)
{
    // Create debounce timer for command completion
    m_commandTimer = new QTimer(this);
    m_commandTimer->setSingleShot(true);
    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 14, 8, 14);
    layout->setSpacing(14);

    m_advancedGroupBox = new QGroupBox("Advanced Camera Settings", this);
    QVBoxLayout *groupLayout = new QVBoxLayout(m_advancedGroupBox);
    groupLayout->setContentsMargins(16, 16, 16, 16);
    groupLayout->setSpacing(10);

    // HDR
    m_hdrCheckBox = new QCheckBox("HDR (High Dynamic Range)", this);
    m_hdrCheckBox->setEnabled(false);
    m_hdrCheckBox->setToolTip("Enhance image quality in high-contrast scenes");
    connect(m_hdrCheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onHDRToggled);
    groupLayout->addWidget(m_hdrCheckBox);

    m_highResolutionModeCheckBox = new QCheckBox(tr("High-Resolution Mode"), m_advancedGroupBox);
    m_highResolutionModeCheckBox->setToolTip(tr("Limits camera output to MJPEG at 720p or higher and up to 60 fps."));
    m_highResolutionModeCheckBox->hide();
    groupLayout->addWidget(m_highResolutionModeCheckBox);
    connect(m_highResolutionModeCheckBox, &QCheckBox::clicked, this, [this](bool enabled) {
        updateMeetSe2AdvancedControls(m_controller->getCurrentState());
        const auto answer = QMessageBox::question(this, tr("Restart Webcam"),
            tr("Changing High-Resolution Mode will restart the webcam and interrupt video and audio for about 15 seconds. "
               "When enabled, this mode limits video to 60 fps. Continue?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer == QMessageBox::Yes)
            m_controller->setMeetSe2HighResolutionMode(enabled);
    });

    m_cameraAutoOrientationCheckBox = new QCheckBox(tr("Camera Auto Orientation"), m_advancedGroupBox);
    m_cameraAutoOrientationCheckBox->setToolTip(tr("Lets the webcam correct the image when it is upside down."));
    m_cameraAutoOrientationCheckBox->hide();
    groupLayout->addWidget(m_cameraAutoOrientationCheckBox);
    connect(m_cameraAutoOrientationCheckBox, &QCheckBox::clicked, this, [this](bool enabled) {
        if (!m_controller->setMeetSe2AutoOrientation(enabled))
            updateMeetSe2AdvancedControls(m_controller->getCurrentState());
    });

    m_statusLightRow = new QWidget(m_advancedGroupBox);
    auto *statusLightLayout = new QHBoxLayout(m_statusLightRow);
    statusLightLayout->setContentsMargins(0, 0, 0, 0);
    m_statusLightCheckBox = new QCheckBox(tr("Camera Status Light"), m_statusLightRow);
    statusLightLayout->addWidget(m_statusLightCheckBox);
    auto *statusLightBrightnessLabel = new QLabel(tr("Brightness"), m_statusLightRow);
    m_statusLightBrightnessSpinBox = new QSpinBox(m_statusLightRow);
    m_statusLightBrightnessSpinBox->setRange(1, 3);
    m_statusLightBrightnessSpinBox->setValue(2);
    m_statusLightBrightnessSpinBox->setKeyboardTracking(false);
    m_statusLightBrightnessSpinBox->setAccessibleName(tr("Camera status light brightness"));
    statusLightBrightnessLabel->setBuddy(m_statusLightBrightnessSpinBox);
    statusLightLayout->addWidget(statusLightBrightnessLabel);
    statusLightLayout->addWidget(m_statusLightBrightnessSpinBox);
    statusLightLayout->addStretch();
    m_statusLightRow->hide();
    groupLayout->addWidget(m_statusLightRow);
    connect(m_statusLightCheckBox, &QCheckBox::clicked, this, [this](bool enabled) {
        if (!m_controller->setMeetSe2StatusLightLevel(enabled ? m_statusLightBrightnessSpinBox->value() : 0))
            updateMeetSe2AdvancedControls(m_controller->getCurrentState());
    });
    connect(m_statusLightBrightnessSpinBox, &QSpinBox::valueChanged, this, [this](int level) {
        if (!m_controller->setMeetSe2StatusLightLevel(level))
            updateMeetSe2AdvancedControls(m_controller->getCurrentState());
    });

    // FOV
    m_fovRow = new QWidget(m_advancedGroupBox);
    QHBoxLayout *fovLayout = new QHBoxLayout(m_fovRow);
    fovLayout->setContentsMargins(0, 0, 0, 0);
    fovLayout->addWidget(new QLabel("Field of View:", this));
    m_fovComboBox = new QComboBox(this);
    m_fovComboBox->addItem("Wide (86°)", 0);
    m_fovComboBox->addItem("Medium (78°)", 1);
    m_fovComboBox->addItem("Narrow (65°)", 2);
    m_fovComboBox->setToolTip("Change the camera's field of view");
    connect(m_fovComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CameraSettingsWidget::onFOVChanged);
    fovLayout->addWidget(m_fovComboBox);
    fovLayout->addStretch();
    groupLayout->addWidget(m_fovRow);

    // Face AE
    m_faceAECheckBox = new QCheckBox("Face-based Auto Exposure", this);
    m_faceAECheckBox->setToolTip("Optimize exposure for faces");
    connect(m_faceAECheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onFaceAEToggled);
    groupLayout->addWidget(m_faceAECheckBox);

    // Face Focus
    m_faceFocusCheckBox = new QCheckBox("Face-based Auto Focus", this);
    m_faceFocusCheckBox->setToolTip("Optimize focus for faces");
    connect(m_faceFocusCheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onFaceFocusToggled);
    groupLayout->addWidget(m_faceFocusCheckBox);

    layout->addWidget(m_advancedGroupBox);

    // Image Controls Group
    QGroupBox *imageGroupBox = new QGroupBox("Image Controls", this);
    QVBoxLayout *imageLayout = new QVBoxLayout(imageGroupBox);
    imageLayout->setContentsMargins(16, 16, 16, 16);
    imageLayout->setSpacing(10);

    m_v4l2ImageControls = new QWidget(imageGroupBox);
    m_v4l2ImageLayout = new QFormLayout(m_v4l2ImageControls);
    m_v4l2ImageLayout->setContentsMargins(0, 0, 0, 0);
    m_exposureModeCombo = new QComboBox(m_v4l2ImageControls);
    m_shutterTimeSpinBox = new QDoubleSpinBox(m_v4l2ImageControls);
    m_shutterTimeSpinBox->setDecimals(1);
    m_shutterTimeSpinBox->setSuffix(tr(" ms"));
    m_shutterTimeSpinBox->setKeyboardTracking(false);
    m_shutterTimeSpinBox->setToolTip(tr("Set how long the sensor collects light for each frame."));
    m_gainSpinBox = new QSpinBox(m_v4l2ImageControls);
    m_gainSpinBox->setKeyboardTracking(false);
    m_gainSpinBox->setToolTip(tr("Adjust sensor gain in Manual Exposure."));
    m_backlightCompensationSpinBox = new QSpinBox(m_v4l2ImageControls);
    m_backlightCompensationSpinBox->setKeyboardTracking(false);
    m_backlightCompensationSpinBox->setToolTip(tr("Increase exposure for a subject lit from behind in Auto or Aperture Priority."));
    m_powerLineFrequencyCombo = new QComboBox(m_v4l2ImageControls);
    m_powerLineFrequencyCombo->setToolTip(tr("Match the local power frequency to reduce flicker under artificial lighting."));
    m_sharpnessSpinBox = new QSpinBox(m_v4l2ImageControls);
    m_sharpnessSpinBox->setKeyboardTracking(false);
    m_sharpnessSpinBox->setToolTip(tr("Adjust how strongly the camera sharpens edges."));
    m_hueSpinBox = new QSpinBox(m_v4l2ImageControls);
    m_hueSpinBox->setKeyboardTracking(false);
    m_hueSpinBox->setToolTip(tr("Shift colors in the camera image."));
    m_v4l2ImageLayout->addRow(tr("Exposure"), m_exposureModeCombo);
    m_v4l2ImageLayout->addRow(tr("Shutter"), m_shutterTimeSpinBox);
    m_v4l2ImageLayout->addRow(tr("Gain"), m_gainSpinBox);
    m_v4l2ImageLayout->addRow(tr("Backlight compensation"), m_backlightCompensationSpinBox);
    m_v4l2ImageLayout->addRow(tr("Anti-flicker"), m_powerLineFrequencyCombo);
    m_v4l2ImageLayout->addRow(tr("Sharpness"), m_sharpnessSpinBox);
    m_v4l2ImageLayout->addRow(tr("Hue"), m_hueSpinBox);
    imageLayout->addWidget(m_v4l2ImageControls);
    m_v4l2ImageControls->hide();

    connect(m_exposureModeCombo, &QComboBox::activated, this, [this](int index) {
        if (!m_controller->setExposureMode(m_exposureModeCombo->itemData(index).toInt()))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_shutterTimeSpinBox, &QDoubleSpinBox::valueChanged, this, [this](double timeMs) {
        if (!m_controller->setShutterTime(qRound(timeMs * 10)))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_gainSpinBox, &QSpinBox::valueChanged, this, [this](int gain) {
        if (!m_controller->setGain(gain))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_backlightCompensationSpinBox, &QSpinBox::valueChanged, this, [this](int compensation) {
        if (!m_controller->setBacklightCompensation(compensation))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_powerLineFrequencyCombo, &QComboBox::activated, this, [this](int index) {
        if (!m_controller->setPowerLineFrequency(m_powerLineFrequencyCombo->itemData(index).toInt()))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_sharpnessSpinBox, &QSpinBox::valueChanged, this, [this](int sharpness) {
        if (!m_controller->setSharpness(sharpness))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });
    connect(m_hueSpinBox, &QSpinBox::valueChanged, this, [this](int hue) {
        if (!m_controller->setHue(hue))
            updateV4l2ImageControls(m_controller->getCurrentState());
    });

    // Brightness
    QHBoxLayout *brightnessLayout = new QHBoxLayout();
    m_brightnessAutoCheckBox = new QCheckBox("Auto", this);
    m_brightnessAutoCheckBox->setToolTip("Enable automatic brightness (disables manual control)");
    connect(m_brightnessAutoCheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onBrightnessAutoToggled);
    brightnessLayout->addWidget(m_brightnessAutoCheckBox);
    brightnessLayout->addWidget(new QLabel("Brightness:", this));
    m_brightnessSlider = new QSlider(Qt::Horizontal, this);
    m_brightnessSlider->setRange(0, 255);
    m_brightnessSlider->setToolTip("Adjust image brightness (0-255)");
    connect(m_brightnessSlider, &QSlider::valueChanged, this, &CameraSettingsWidget::onBrightnessChanged);
    brightnessLayout->addWidget(m_brightnessSlider);
    imageLayout->addLayout(brightnessLayout);

    // Contrast
    QHBoxLayout *contrastLayout = new QHBoxLayout();
    m_contrastAutoCheckBox = new QCheckBox("Auto", this);
    m_contrastAutoCheckBox->setToolTip("Enable automatic contrast (disables manual control)");
    connect(m_contrastAutoCheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onContrastAutoToggled);
    contrastLayout->addWidget(m_contrastAutoCheckBox);
    contrastLayout->addWidget(new QLabel("Contrast:", this));
    m_contrastSlider = new QSlider(Qt::Horizontal, this);
    m_contrastSlider->setRange(0, 255);
    m_contrastSlider->setToolTip("Adjust image contrast (0-255)");
    connect(m_contrastSlider, &QSlider::valueChanged, this, &CameraSettingsWidget::onContrastChanged);
    contrastLayout->addWidget(m_contrastSlider);
    imageLayout->addLayout(contrastLayout);

    // Saturation
    QHBoxLayout *saturationLayout = new QHBoxLayout();
    m_saturationAutoCheckBox = new QCheckBox("Auto", this);
    m_saturationAutoCheckBox->setToolTip("Enable automatic saturation (disables manual control)");
    connect(m_saturationAutoCheckBox, &QCheckBox::toggled, this, &CameraSettingsWidget::onSaturationAutoToggled);
    saturationLayout->addWidget(m_saturationAutoCheckBox);
    saturationLayout->addWidget(new QLabel("Saturation:", this));
    m_saturationSlider = new QSlider(Qt::Horizontal, this);
    m_saturationSlider->setRange(0, 255);
    m_saturationSlider->setToolTip("Adjust color saturation (0-255)");
    connect(m_saturationSlider, &QSlider::valueChanged, this, &CameraSettingsWidget::onSaturationChanged);
    saturationLayout->addWidget(m_saturationSlider);
    imageLayout->addLayout(saturationLayout);

    // White Balance
    QHBoxLayout *wbLayout = new QHBoxLayout();
    wbLayout->addWidget(new QLabel("White Balance:", this));
    m_whiteBalanceComboBox = new QComboBox(this);
    m_whiteBalanceComboBox->addItem("Auto", static_cast<int>(Device::DevWhiteBalanceAuto));
    m_whiteBalanceComboBox->addItem("Daylight", static_cast<int>(Device::DevWhiteBalanceDaylight));
    m_whiteBalanceComboBox->addItem("Fluorescent", static_cast<int>(Device::DevWhiteBalanceFluorescent));
    m_whiteBalanceComboBox->addItem("Tungsten", static_cast<int>(Device::DevWhiteBalanceTungsten));
    m_whiteBalanceComboBox->addItem("Flash", static_cast<int>(Device::DevWhiteBalanceFlash));
    m_whiteBalanceComboBox->addItem("Fine", static_cast<int>(Device::DevWhiteBalanceFine));
    m_whiteBalanceComboBox->addItem("Cloudy", static_cast<int>(Device::DevWhiteBalanceCloudy));
    m_whiteBalanceComboBox->addItem("Shade", static_cast<int>(Device::DevWhiteBalanceShade));
    m_whiteBalanceComboBox->addItem("Manual (Kelvin)", static_cast<int>(Device::DevWhiteBalanceManual));
    m_whiteBalanceComboBox->setToolTip("Adjust white balance for lighting conditions");
    connect(m_whiteBalanceComboBox, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &CameraSettingsWidget::onWhiteBalanceChanged);
    wbLayout->addWidget(m_whiteBalanceComboBox);
    wbLayout->addStretch();
    imageLayout->addLayout(wbLayout);

    QHBoxLayout *wbKelvinLayout = new QHBoxLayout();
    wbKelvinLayout->setContentsMargins(20, 0, 0, 0);
    wbKelvinLayout->setSpacing(8);
    m_whiteBalanceKelvinSlider = new QSlider(Qt::Horizontal, this);
    m_whiteBalanceKelvinSlider->setRange(2000, 10000);
    m_whiteBalanceKelvinSlider->setSingleStep(100);
    m_whiteBalanceKelvinSlider->setEnabled(false);
    m_whiteBalanceKelvinSlider->setValue(5000);
    connect(m_whiteBalanceKelvinSlider, &QSlider::valueChanged,
            this, &CameraSettingsWidget::onWhiteBalanceKelvinChanged);
    wbKelvinLayout->addWidget(m_whiteBalanceKelvinSlider, 1);
    m_whiteBalanceKelvinLabel = new QLabel("5000 K", this);
    m_whiteBalanceKelvinLabel->setEnabled(false);
    wbKelvinLayout->addWidget(m_whiteBalanceKelvinLabel);
    imageLayout->addLayout(wbKelvinLayout);

    m_whiteBalanceChannelControls = new QWidget(imageGroupBox);
    auto *channelLayout = new QFormLayout(m_whiteBalanceChannelControls);
    channelLayout->setContentsMargins(20, 0, 0, 0);
    m_redBalanceSpinBox = new QSpinBox(m_whiteBalanceChannelControls);
    m_blueBalanceSpinBox = new QSpinBox(m_whiteBalanceChannelControls);
    m_redBalanceSpinBox->setKeyboardTracking(false);
    m_blueBalanceSpinBox->setKeyboardTracking(false);
    channelLayout->addRow(tr("Red balance"), m_redBalanceSpinBox);
    channelLayout->addRow(tr("Blue balance"), m_blueBalanceSpinBox);
    imageLayout->addWidget(m_whiteBalanceChannelControls);
    m_whiteBalanceChannelControls->hide();

    const auto setChannels = [this]() {
        const V4l2Backend::WhiteBalanceChannels channels{
            m_redBalanceSpinBox->value(), m_blueBalanceSpinBox->value()
        };
        if (!m_controller->setWhiteBalanceChannels(channels))
            updateFromState(m_controller->getCurrentState());
    };
    connect(m_redBalanceSpinBox, &QSpinBox::valueChanged, this, setChannels);
    connect(m_blueBalanceSpinBox, &QSpinBox::valueChanged, this, setChannels);

    layout->addWidget(imageGroupBox);

    m_microphoneGroupBox = new QGroupBox(tr("Microphone"), this);
    auto *microphoneLayout = new QFormLayout(m_microphoneGroupBox);
    m_noiseReductionCombo = new QComboBox(m_microphoneGroupBox);
    using NoiseReduction = V4l2Backend::MeetSe2NoiseReduction;
    m_noiseReductionCombo->addItem(tr("Off"), static_cast<int>(NoiseReduction::Off));
    m_noiseReductionCombo->addItem(tr("Weak"), static_cast<int>(NoiseReduction::Weak));
    m_noiseReductionCombo->addItem(tr("Medium"), static_cast<int>(NoiseReduction::Medium));
    m_noiseReductionCombo->addItem(tr("Strong"), static_cast<int>(NoiseReduction::Strong));
    m_noiseReductionLabel = new QLabel(tr("Noise reduction"), m_microphoneGroupBox);
    m_noiseReductionLabel->setBuddy(m_noiseReductionCombo);
    microphoneLayout->addRow(m_noiseReductionLabel, m_noiseReductionCombo);

    m_radioDistanceCombo = new QComboBox(m_microphoneGroupBox);
    using RadioDistance = V4l2Backend::MeetSe2RadioDistance;
    m_radioDistanceCombo->addItem(tr("Close"), static_cast<int>(RadioDistance::Close));
    m_radioDistanceCombo->addItem(tr("Standard"), static_cast<int>(RadioDistance::Standard));
    m_radioDistanceCombo->addItem(tr("Far"), static_cast<int>(RadioDistance::Far));
    m_radioDistanceCombo->setToolTip(tr("Select a pickup distance for the built-in microphone."));
    m_radioDistanceLabel = new QLabel(tr("Radio Distance"), m_microphoneGroupBox);
    m_radioDistanceLabel->setBuddy(m_radioDistanceCombo);
    microphoneLayout->addRow(m_radioDistanceLabel, m_radioDistanceCombo);

    m_microphoneAutoGainCheckBox = new QCheckBox(tr("Auto Gain"), m_microphoneGroupBox);
    m_microphoneAutoGainCheckBox->setToolTip(tr("Adjust the built-in microphone's gain automatically."));
    microphoneLayout->addRow(m_microphoneAutoGainCheckBox);
    m_disableMicrophoneCheckBox = new QCheckBox(tr("Disable Microphone"), m_microphoneGroupBox);
    microphoneLayout->addRow(m_disableMicrophoneCheckBox);
    layout->addWidget(m_microphoneGroupBox);
    m_microphoneGroupBox->hide();

    connect(m_noiseReductionCombo, &QComboBox::activated, this, [this](int index) {
        const auto level = static_cast<NoiseReduction>(m_noiseReductionCombo->itemData(index).toInt());
        if (!m_controller->setMeetSe2NoiseReduction(level))
            updateMicrophoneControls(m_controller->getCurrentState());
    });
    connect(m_radioDistanceCombo, &QComboBox::activated, this, [this](int index) {
        const auto distance = static_cast<RadioDistance>(m_radioDistanceCombo->itemData(index).toInt());
        if (!m_controller->setMeetSe2RadioDistance(distance))
            updateMicrophoneControls(m_controller->getCurrentState());
    });
    connect(m_microphoneAutoGainCheckBox, &QCheckBox::toggled, this, [this](bool enabled) {
        if (!m_controller->setMeetSe2AudioAutoGain(enabled))
            updateMicrophoneControls(m_controller->getCurrentState());
    });
    connect(m_disableMicrophoneCheckBox, &QCheckBox::clicked, this, [this](bool disabled) {
        const auto answer = QMessageBox::question(this, tr("Restart Webcam"),
            tr("Changing this setting will restart the webcam and interrupt video and audio for about 15 seconds. Continue?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes || !m_controller->setMeetSe2MicrophoneEnabled(!disabled))
            updateMicrophoneControls(m_controller->getCurrentState());
    });

    m_sleepGroupBox = new QGroupBox(tr("Sleep"), this);
    auto *sleepLayout = new QFormLayout(m_sleepGroupBox);
    m_sleepButton = new QPushButton(tr("Sleep Camera"), m_sleepGroupBox);
    sleepLayout->addRow(m_sleepButton);

    m_sleepBackgroundCombo = new QComboBox(m_sleepGroupBox);
    m_sleepBackgroundCombo->addItem(tr("Black"), 0);
    m_sleepBackgroundCombo->addItem(tr("Come back soon"), 1);
    m_sleepBackgroundCombo->setAccessibleName(tr("Sleep background"));
    m_sleepBackgroundCombo->setPlaceholderText(tr("Select a built-in background"));
    m_sleepBackgroundCombo->setToolTip(tr("Applies the next time the camera goes to sleep."));
    m_sleepBackgroundLabel = new QLabel(tr("Background"), m_sleepGroupBox);
    m_sleepBackgroundLabel->setBuddy(m_sleepBackgroundCombo);
    sleepLayout->addRow(m_sleepBackgroundLabel, m_sleepBackgroundCombo);

    m_uploadSleepBackgroundButton = new QPushButton(tr("Upload Custom Background…"), m_sleepGroupBox);
    m_uploadSleepBackgroundButton->setToolTip(tr("Upload a JPEG or PNG to the camera's custom sleep background slot."));
    sleepLayout->addRow(m_uploadSleepBackgroundButton);
    connect(m_uploadSleepBackgroundButton, &QPushButton::clicked, this, &CameraSettingsWidget::uploadSleepBackground);

    m_autoSleepCheckBox = new QCheckBox(tr("Auto Sleep"), m_sleepGroupBox);
    m_autoSleepTimeout = new QWidget(m_sleepGroupBox);
    auto *timeoutLayout = new QHBoxLayout(m_autoSleepTimeout);
    timeoutLayout->setContentsMargins(0, 0, 0, 0);
    m_autoSleepHours = new QSpinBox(m_autoSleepTimeout);
    m_autoSleepMinutes = new QSpinBox(m_autoSleepTimeout);
    m_autoSleepSeconds = new QSpinBox(m_autoSleepTimeout);
    m_autoSleepHours->setSuffix(tr(" h"));
    m_autoSleepMinutes->setSuffix(tr(" min"));
    m_autoSleepSeconds->setSuffix(tr(" s"));
    m_autoSleepHours->setAccessibleName(tr("Auto Sleep hours"));
    m_autoSleepMinutes->setAccessibleName(tr("Auto Sleep minutes"));
    m_autoSleepSeconds->setAccessibleName(tr("Auto Sleep seconds"));
    for (auto *field : {m_autoSleepHours, m_autoSleepMinutes, m_autoSleepSeconds}) {
        field->setKeyboardTracking(false);
        timeoutLayout->addWidget(field);
    }
    timeoutLayout->addStretch();
    setAutoSleepTimeoutSeconds(120);
    sleepLayout->addRow(m_autoSleepCheckBox, m_autoSleepTimeout);

    m_sleepMicrophoneCheckBox = new QCheckBox(tr("Keep microphone active during sleep"), m_sleepGroupBox);
    sleepLayout->addRow(m_sleepMicrophoneCheckBox);
    layout->addWidget(m_sleepGroupBox);
    m_sleepGroupBox->hide();

    connect(m_sleepButton, &QPushButton::clicked, this, [this]() {
        const auto state = m_controller->getCurrentState();
        if (state.meetSe2Sleeping && m_controller->setMeetSe2Sleeping(!*state.meetSe2Sleeping))
            m_sleepButton->setEnabled(false);
    });
    connect(m_sleepBackgroundCombo, &QComboBox::activated, this, [this](int index) {
        const int background = m_sleepBackgroundCombo->itemData(index).toInt();
        if (!m_controller->setMeetSe2SleepBackground(background))
            updateSleepControls(m_controller->getCurrentState());
    });
    connect(m_autoSleepCheckBox, &QCheckBox::clicked, this, [this](bool enabled) {
        const int seconds = autoSleepTimeoutSeconds();
        if (!m_controller->setMeetSe2AutoSleepSeconds(enabled ? seconds : -seconds))
            updateSleepControls(m_controller->getCurrentState());
    });
    const auto updateTimeout = [this]() {
        const int seconds = qBound(1, autoSleepTimeoutSeconds(), m_autoSleepTimeoutLimit);
        setAutoSleepTimeoutSeconds(seconds);
        if (!m_controller->setMeetSe2AutoSleepSeconds(m_autoSleepCheckBox->isChecked() ? seconds : -seconds))
            updateSleepControls(m_controller->getCurrentState());
    };
    for (auto *field : {m_autoSleepHours, m_autoSleepMinutes, m_autoSleepSeconds})
        connect(field, &QSpinBox::valueChanged, this, updateTimeout);
    connect(m_sleepMicrophoneCheckBox, &QCheckBox::clicked, this, [this](bool enabled) {
        if (!m_controller->setMeetSe2MicrophoneDuringSleep(enabled))
            updateSleepControls(m_controller->getCurrentState());
    });

    layout->addStretch();
}

void CameraSettingsWidget::onHDRToggled(bool checked)
{
    m_userInitiated = true;
    if (!m_controller->setHDR(checked) && m_controller->hasV4l2HDR()) {
        m_userInitiated = false;
        setHDREnabled(m_controller->getCurrentState().hdrEnabled);
        return;
    }
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onFOVChanged(int index)
{
    m_userInitiated = true;
    m_controller->setFOV(index);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onFaceAEToggled(bool checked)
{
    m_userInitiated = true;
    m_controller->setFaceAE(checked);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onFaceFocusToggled(bool checked)
{
    m_userInitiated = true;
    m_controller->setFaceFocus(checked);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onBrightnessAutoToggled(bool checked)
{
    m_userInitiated = true;
    m_brightnessSlider->setEnabled(!checked);
    if (checked) {
        // Reset to default (neutral) value - send BEFORE setting auto flag
        auto range = m_controller->getBrightnessRange();
        int defaultVal = range.valid ? range.defaultValue : 50;
        m_brightnessSlider->blockSignals(true);
        m_brightnessSlider->setValue(defaultVal);
        m_brightnessSlider->blockSignals(false);
        m_controller->setBrightness(defaultVal);
    } else {
        // When switching to manual, send current slider value
        m_controller->setBrightness(m_brightnessSlider->value());
    }
    // Set auto flag AFTER sending the value
    m_controller->setBrightnessAuto(checked);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onBrightnessChanged(int value)
{
    m_userInitiated = true;
    m_controller->setBrightness(value);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onContrastAutoToggled(bool checked)
{
    m_userInitiated = true;
    m_contrastSlider->setEnabled(!checked);
    if (checked) {
        // Reset to default (neutral) value - send BEFORE setting auto flag
        auto range = m_controller->getContrastRange();
        int defaultVal = range.valid ? range.defaultValue : 50;
        m_contrastSlider->blockSignals(true);
        m_contrastSlider->setValue(defaultVal);
        m_contrastSlider->blockSignals(false);
        m_controller->setContrast(defaultVal);
    } else {
        // When switching to manual, send current slider value
        m_controller->setContrast(m_contrastSlider->value());
    }
    // Set auto flag AFTER sending the value
    m_controller->setContrastAuto(checked);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onContrastChanged(int value)
{
    m_userInitiated = true;
    m_controller->setContrast(value);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onSaturationAutoToggled(bool checked)
{
    m_userInitiated = true;
    m_saturationSlider->setEnabled(!checked);
    if (checked) {
        // Reset to default (neutral) value - send BEFORE setting auto flag
        auto range = m_controller->getSaturationRange();
        int defaultVal = range.valid ? range.defaultValue : 50;
        m_saturationSlider->blockSignals(true);
        m_saturationSlider->setValue(defaultVal);
        m_saturationSlider->blockSignals(false);
        m_controller->setSaturation(defaultVal);
    } else {
        // When switching to manual, send current slider value
        m_controller->setSaturation(m_saturationSlider->value());
    }
    // Set auto flag AFTER sending the value
    m_controller->setSaturationAuto(checked);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onSaturationChanged(int value)
{
    m_userInitiated = true;
    m_controller->setSaturation(value);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onWhiteBalanceChanged(int index)
{
    Q_UNUSED(index);
    const int mode = m_whiteBalanceComboBox->currentData().toInt();
    updateWhiteBalanceControls(mode);

    m_userInitiated = true;
    const bool applied = mode == static_cast<int>(Device::DevWhiteBalanceManual) && !m_controller->isV4l2Only()
        ? m_controller->setWhiteBalanceManual(m_whiteBalanceKelvinSlider->value())
        : m_controller->setWhiteBalance(mode);
    if (!applied) {
        m_userInitiated = false;
        setWhiteBalance(m_controller->getCurrentState().whiteBalance);
        return;
    }
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::onWhiteBalanceKelvinChanged(int value)
{
    updateWhiteBalanceKelvinLabel(value);
    if (m_whiteBalanceComboBox->currentData().toInt() != static_cast<int>(Device::DevWhiteBalanceManual)) {
        return;
    }

    m_userInitiated = true;
    m_controller->setWhiteBalanceManual(value);
    m_commandTimer->start(1000);
}

void CameraSettingsWidget::updateFromState(const CameraController::CameraState &state)
{
    applyControlRanges();
    updateMeetSe2AdvancedControls(state);
    updateV4l2ImageControls(state);
    updateMicrophoneControls(state);
    updateSleepControls(state);

    // Only update if state differs, not user-initiated, command timer expired, and not settling
    bool commandInFlight = m_commandTimer->isActive();
    bool isSettling = m_controller->isSettling();

    if (!m_userInitiated && !commandInFlight && !isSettling) {
        if (m_hdrCheckBox->isChecked() != state.hdrEnabled) {
            m_hdrCheckBox->blockSignals(true);
            m_hdrCheckBox->setChecked(state.hdrEnabled);
            m_hdrCheckBox->blockSignals(false);
        }

        if (m_fovComboBox->currentIndex() != state.fovMode) {
            m_fovComboBox->blockSignals(true);
            m_fovComboBox->setCurrentIndex(state.fovMode);
            m_fovComboBox->blockSignals(false);
        }

        if (m_faceAECheckBox->isChecked() != state.faceAEEnabled) {
            m_faceAECheckBox->blockSignals(true);
            m_faceAECheckBox->setChecked(state.faceAEEnabled);
            m_faceAECheckBox->blockSignals(false);
        }

        if (m_faceFocusCheckBox->isChecked() != state.faceFocusEnabled) {
            m_faceFocusCheckBox->blockSignals(true);
            m_faceFocusCheckBox->setChecked(state.faceFocusEnabled);
            m_faceFocusCheckBox->blockSignals(false);
        }

        // Image controls - DON'T update auto checkboxes from camera state
        // These are UI-only flags (camera doesn't have auto brightness/contrast/saturation)
        // The checkboxes are only updated via user interaction or config load
    }

    // Always update slider values when in auto mode (to show polled values)
    // When not in auto mode, only update if not user-initiated
    if (!m_userInitiated && !commandInFlight && !isSettling) {
        if (m_brightnessSlider->value() != state.brightness) {
            m_brightnessSlider->blockSignals(true);
            m_brightnessSlider->setValue(state.brightness);
            m_brightnessSlider->blockSignals(false);
        }

        if (m_contrastSlider->value() != state.contrast) {
            m_contrastSlider->blockSignals(true);
            m_contrastSlider->setValue(state.contrast);
            m_contrastSlider->blockSignals(false);
        }

        if (m_saturationSlider->value() != state.saturation) {
            m_saturationSlider->blockSignals(true);
            m_saturationSlider->setValue(state.saturation);
            m_saturationSlider->blockSignals(false);
        }
    }

    int desiredWbIndex = m_whiteBalanceComboBox->findData(state.whiteBalance);
    if (!m_userInitiated && !commandInFlight && !isSettling && desiredWbIndex >= 0 &&
        m_whiteBalanceComboBox->currentIndex() != desiredWbIndex) {
        m_whiteBalanceComboBox->blockSignals(true);
        m_whiteBalanceComboBox->setCurrentIndex(desiredWbIndex);
        m_whiteBalanceComboBox->blockSignals(false);
    }

    updateWhiteBalanceControls(state.whiteBalance);

    if (state.whiteBalanceChannels) {
        const QSignalBlocker redBlocker(m_redBalanceSpinBox);
        const QSignalBlocker blueBlocker(m_blueBalanceSpinBox);
        if (m_redBalanceSpinBox->value() != state.whiteBalanceChannels->red)
            m_redBalanceSpinBox->setValue(state.whiteBalanceChannels->red);
        if (m_blueBalanceSpinBox->value() != state.whiteBalanceChannels->blue)
            m_blueBalanceSpinBox->setValue(state.whiteBalanceChannels->blue);
    }

    if (!m_userInitiated && !commandInFlight && !isSettling) {
        int clampedKelvin = std::clamp(state.whiteBalanceKelvin,
            m_whiteBalanceKelvinSlider->minimum(), m_whiteBalanceKelvinSlider->maximum());
        if (m_whiteBalanceKelvinSlider->value() != clampedKelvin) {
            m_whiteBalanceKelvinSlider->blockSignals(true);
            m_whiteBalanceKelvinSlider->setValue(clampedKelvin);
            m_whiteBalanceKelvinSlider->blockSignals(false);
        }
    }
    updateWhiteBalanceKelvinLabel(m_whiteBalanceKelvinSlider->value());

    // Clear user-initiated flag when command timer expires
    if (!commandInFlight && m_userInitiated) {
        m_userInitiated = false;
    }
}

void CameraSettingsWidget::applyControlRanges()
{
    if (!m_controller) {
        return;
    }

    const auto applyRange = [](const CameraController::ParamRange &range, QSlider *slider, bool &applied, const QString &tooltip) {
        if (!slider || !range.valid) {
            return;
        }
        const int step = std::max(1, range.step);
        const bool rangeChanged = !applied || slider->minimum() != range.min || slider->maximum() != range.max;
        if (rangeChanged) {
            int value = std::clamp(slider->value(), range.min, range.max);
            slider->blockSignals(true);
            slider->setRange(range.min, range.max);
            slider->setSingleStep(step);
            slider->setPageStep(step * 5);
            slider->setValue(value);
            slider->blockSignals(false);
            applied = true;
        } else {
            slider->setSingleStep(step);
            slider->setPageStep(step * 5);
        }
        slider->setToolTip(tooltip.arg(range.min).arg(range.max));
    };

    applyRange(m_controller->getBrightnessRange(), m_brightnessSlider, m_brightnessRangeApplied,
               QStringLiteral("Adjust image brightness (%1-%2)"));
    applyRange(m_controller->getContrastRange(), m_contrastSlider, m_contrastRangeApplied,
               QStringLiteral("Adjust image contrast (%1-%2)"));
    applyRange(m_controller->getSaturationRange(), m_saturationSlider, m_saturationRangeApplied,
               QStringLiteral("Adjust color saturation (%1-%2)"));

    const auto wbRange = m_controller->getWhiteBalanceKelvinRange();
    if (wbRange.valid) {
        applyRange(wbRange, m_whiteBalanceKelvinSlider, m_whiteBalanceRangeApplied,
                   QStringLiteral("Manual color temperature (%1-%2 K)"));
        updateWhiteBalanceKelvinLabel(m_whiteBalanceKelvinSlider->value());
    }
}

void CameraSettingsWidget::updateWhiteBalanceControls(int mode)
{
    const bool manualSelected = (mode == static_cast<int>(Device::DevWhiteBalanceManual));
    const bool rangeAvailable = m_controller->getWhiteBalanceKelvinRange().valid;
    const bool enableManual = manualSelected && rangeAvailable;
    const bool channelsSelected = mode == Config::kManualWhiteBalanceChannels &&
                                  m_controller->hasV4l2WhiteBalanceChannels();
    m_whiteBalanceKelvinSlider->setVisible(!channelsSelected);
    m_whiteBalanceKelvinLabel->setVisible(!channelsSelected);
    m_whiteBalanceKelvinSlider->setEnabled(enableManual);
    m_whiteBalanceKelvinLabel->setEnabled(enableManual);
    m_whiteBalanceChannelControls->setVisible(channelsSelected);
}

void CameraSettingsWidget::refreshV4l2ImageControls()
{
    m_microphoneGroupBox->hide();
    m_sleepGroupBox->hide();
    m_highResolutionModeCheckBox->hide();
    m_cameraAutoOrientationCheckBox->hide();
    m_statusLightRow->hide();
    const QSignalBlocker exposureBlocker(m_exposureModeCombo);
    const QSignalBlocker shutterBlocker(m_shutterTimeSpinBox);
    const QSignalBlocker frequencyBlocker(m_powerLineFrequencyCombo);
    const auto populateMenu = [](QComboBox *combo, const std::vector<int> &values, const QStringList &labels) {
        combo->clear();
        for (int value : values) {
            if (value >= 0 && value < labels.size())
                combo->addItem(labels.at(value), value);
        }
    };
    const auto &exposureModes = m_controller->getV4l2ExposureModes();
    populateMenu(m_exposureModeCombo, exposureModes,
                 {tr("Auto"), tr("Manual"), tr("Shutter priority"), tr("Aperture priority")});
    populateMenu(m_powerLineFrequencyCombo, m_controller->getV4l2PowerLineFrequencies(),
                 {tr("Disabled"), tr("50 Hz"), tr("60 Hz"), tr("Auto")});

    const bool hasShutter = std::any_of(exposureModes.begin(), exposureModes.end(), [this](int mode) {
        return m_controller->canSetShutterTime(mode);
    });
    if (hasShutter) {
        const auto range = m_controller->getV4l2ShutterRange();
        m_shutterTimeSpinBox->setRange(range.min / 10.0, range.max / 10.0);
        m_shutterTimeSpinBox->setSingleStep(range.step / 10.0);
        m_shutterTimeSpinBox->setValue(range.defaultValue / 10.0);
    }
    m_shutterTimeSpinBox->setEnabled(false);

    const auto setupSpinBox = [](QSpinBox *spinBox, const CameraController::ParamRange &range) {
        if (!range.valid)
            return;
        const QSignalBlocker blocker(spinBox);
        spinBox->setRange(range.min, range.max);
        spinBox->setSingleStep(range.step);
        spinBox->setValue(range.defaultValue);
    };
    const auto gainRange = m_controller->getV4l2GainRange();
    const auto sharpnessRange = m_controller->getV4l2SharpnessRange();
    const auto backlightRange = m_controller->getV4l2BacklightCompensationRange();
    const auto hueRange = m_controller->getV4l2HueRange();
    setupSpinBox(m_gainSpinBox, gainRange);
    setupSpinBox(m_sharpnessSpinBox, sharpnessRange);
    setupSpinBox(m_backlightCompensationSpinBox, backlightRange);
    setupSpinBox(m_hueSpinBox, hueRange);
    const bool hasChannels = m_controller->hasV4l2WhiteBalanceChannels();
    {
        const QSignalBlocker blocker(m_whiteBalanceComboBox);
        const int index = m_whiteBalanceComboBox->findData(Config::kManualWhiteBalanceChannels);
        if (hasChannels && index < 0)
            m_whiteBalanceComboBox->addItem(tr("Manual (Red/Blue)"), Config::kManualWhiteBalanceChannels);
        else if (!hasChannels && index >= 0)
            m_whiteBalanceComboBox->removeItem(index);
    }
    if (hasChannels) {
        setupSpinBox(m_redBalanceSpinBox, m_controller->getV4l2RedBalanceRange());
        setupSpinBox(m_blueBalanceSpinBox, m_controller->getV4l2BlueBalanceRange());
    }
    updateWhiteBalanceControls(getWhiteBalance());
    m_gainSpinBox->setEnabled(false);
    m_backlightCompensationSpinBox->setEnabled(false);

    const auto showField = [this](QWidget *field, bool visible) {
        field->setVisible(visible);
        m_v4l2ImageLayout->labelForField(field)->setVisible(visible);
    };
    showField(m_exposureModeCombo, m_exposureModeCombo->count() > 0);
    showField(m_shutterTimeSpinBox, hasShutter);
    showField(m_gainSpinBox, gainRange.valid);
    showField(m_backlightCompensationSpinBox, backlightRange.valid);
    showField(m_powerLineFrequencyCombo, m_powerLineFrequencyCombo->count() > 0);
    showField(m_sharpnessSpinBox, sharpnessRange.valid);
    showField(m_hueSpinBox, hueRange.valid);
    m_v4l2ImageControls->setVisible(m_exposureModeCombo->count() > 0 || hasShutter || gainRange.valid ||
                                   m_powerLineFrequencyCombo->count() > 0 || sharpnessRange.valid ||
                                   backlightRange.valid || hueRange.valid);
}

void CameraSettingsWidget::updateV4l2ImageControls(const CameraController::CameraState &state)
{
    if (m_v4l2ImageControls->isHidden())
        return;

    const QSignalBlocker exposureBlocker(m_exposureModeCombo);
    const QSignalBlocker shutterBlocker(m_shutterTimeSpinBox);
    const QSignalBlocker frequencyBlocker(m_powerLineFrequencyCombo);
    m_exposureModeCombo->setCurrentIndex(m_exposureModeCombo->findData(state.exposureMode));
    m_powerLineFrequencyCombo->setCurrentIndex(m_powerLineFrequencyCombo->findData(state.powerLineFrequency));
    m_shutterTimeSpinBox->setEnabled(m_controller->canSetShutterTime(state.exposureMode));
    if (state.shutterTime > 0 && state.shutterTime != qRound(m_shutterTimeSpinBox->value() * 10))
        m_shutterTimeSpinBox->setValue(state.shutterTime / 10.0);

    const auto updateSpinBox = [](QSpinBox *spinBox, int value) {
        if (value >= spinBox->minimum() && value <= spinBox->maximum() && spinBox->value() != value) {
            const QSignalBlocker blocker(spinBox);
            spinBox->setValue(value);
        }
    };
    m_gainSpinBox->setEnabled(m_controller->canSetGain(state.exposureMode));
    m_backlightCompensationSpinBox->setEnabled(m_controller->canSetBacklightCompensation(state.exposureMode));
    updateSpinBox(m_gainSpinBox, state.gain);
    updateSpinBox(m_sharpnessSpinBox, state.sharpness);
    updateSpinBox(m_backlightCompensationSpinBox, state.backlightCompensation);
    if (state.hue)
        updateSpinBox(m_hueSpinBox, *state.hue);
}

void CameraSettingsWidget::updateMeetSe2AdvancedControls(const CameraController::CameraState &state)
{
    const QSignalBlocker highResolutionBlocker(m_highResolutionModeCheckBox);
    const QSignalBlocker orientationBlocker(m_cameraAutoOrientationCheckBox);
    m_highResolutionModeCheckBox->setVisible(state.meetSe2HighResolutionMode.has_value());
    m_highResolutionModeCheckBox->setEnabled(!m_controller->isMeetSe2SleepBackgroundUploading());
    m_highResolutionModeCheckBox->setChecked(state.meetSe2HighResolutionMode.value_or(false));
    m_cameraAutoOrientationCheckBox->setVisible(state.meetSe2AutoOrientation.has_value());
    m_cameraAutoOrientationCheckBox->setChecked(state.meetSe2AutoOrientation.value_or(false));
    const QSignalBlocker statusLightBlocker(m_statusLightCheckBox);
    const QSignalBlocker statusLightBrightnessBlocker(m_statusLightBrightnessSpinBox);
    const int lightLevel = state.meetSe2StatusLightLevel.value_or(0);
    m_statusLightRow->setVisible(state.meetSe2StatusLightLevel.has_value());
    m_statusLightCheckBox->setChecked(lightLevel > 0);
    m_statusLightBrightnessSpinBox->setEnabled(lightLevel > 0);
    if (lightLevel > 0)
        m_statusLightBrightnessSpinBox->setValue(lightLevel);
    m_advancedGroupBox->setVisible(!m_controller->isV4l2Only() || m_controller->hasV4l2HDR() ||
                                  state.meetSe2HighResolutionMode || state.meetSe2AutoOrientation ||
                                  state.meetSe2StatusLightLevel);
}

void CameraSettingsWidget::updateMicrophoneControls(const CameraController::CameraState &state)
{
    const bool hasNoiseReduction = state.meetSe2NoiseReduction.has_value();
    const bool hasAutoGain = state.meetSe2AudioAutoGain.has_value();
    const bool hasRadioDistance = state.meetSe2RadioDistance.has_value();
    const bool hasMicrophoneEnabled = state.meetSe2MicrophoneEnabled.has_value();
    m_noiseReductionLabel->setVisible(hasNoiseReduction);
    m_noiseReductionCombo->setVisible(hasNoiseReduction);
    m_microphoneAutoGainCheckBox->setVisible(hasAutoGain);
    m_radioDistanceLabel->setVisible(hasRadioDistance);
    m_radioDistanceCombo->setVisible(hasRadioDistance);
    m_disableMicrophoneCheckBox->setVisible(hasMicrophoneEnabled);
    m_disableMicrophoneCheckBox->setEnabled(!m_controller->isMeetSe2SleepBackgroundUploading());
    m_microphoneGroupBox->setVisible(hasNoiseReduction || hasAutoGain || hasRadioDistance || hasMicrophoneEnabled);

    const QSignalBlocker noiseBlocker(m_noiseReductionCombo);
    const QSignalBlocker gainBlocker(m_microphoneAutoGainCheckBox);
    const QSignalBlocker distanceBlocker(m_radioDistanceCombo);
    const QSignalBlocker disableBlocker(m_disableMicrophoneCheckBox);
    if (hasNoiseReduction)
        m_noiseReductionCombo->setCurrentIndex(m_noiseReductionCombo->findData(static_cast<int>(*state.meetSe2NoiseReduction)));
    if (hasAutoGain)
        m_microphoneAutoGainCheckBox->setChecked(*state.meetSe2AudioAutoGain);
    if (hasRadioDistance)
        m_radioDistanceCombo->setCurrentIndex(m_radioDistanceCombo->findData(static_cast<int>(*state.meetSe2RadioDistance)));
    if (hasMicrophoneEnabled)
        m_disableMicrophoneCheckBox->setChecked(!*state.meetSe2MicrophoneEnabled);
}

int CameraSettingsWidget::autoSleepTimeoutSeconds() const
{
    return m_autoSleepHours->value() * 3600 + m_autoSleepMinutes->value() * 60 + m_autoSleepSeconds->value();
}

void CameraSettingsWidget::setAutoSleepTimeoutSeconds(int timeout)
{
    const int hours = timeout / 3600;
    const int minutes = (timeout % 3600) / 60;
    const int seconds = timeout % 60;
    const int maxHours = m_autoSleepTimeoutLimit / 3600;
    const int maxMinutes = (m_autoSleepTimeoutLimit % 3600) / 60;
    const bool lastHour = hours == maxHours;
    const bool lastMinute = lastHour && minutes == maxMinutes;

    const QSignalBlocker hoursBlocker(m_autoSleepHours);
    const QSignalBlocker minutesBlocker(m_autoSleepMinutes);
    const QSignalBlocker secondsBlocker(m_autoSleepSeconds);
    m_autoSleepHours->setRange(0, maxHours);
    m_autoSleepMinutes->setRange(0, lastHour ? maxMinutes : 59);
    m_autoSleepSeconds->setRange(hours == 0 && minutes == 0 ? 1 : 0,
                                 lastMinute ? m_autoSleepTimeoutLimit % 60 : 59);
    m_autoSleepHours->setValue(hours);
    m_autoSleepMinutes->setValue(minutes);
    m_autoSleepSeconds->setValue(seconds);
}

void CameraSettingsWidget::updateSleepControls(const CameraController::CameraState &state)
{
    const bool hasSleep = state.meetSe2Sleeping.has_value();
    const bool hasBackground = state.meetSe2SleepBackgroundIndex.has_value();
    const bool hasTimer = state.meetSe2AutoSleepSeconds.has_value();
    const bool hasMicrophone = state.meetSe2MicrophoneDuringSleep.has_value();
    m_sleepGroupBox->setVisible(hasSleep || hasBackground || hasTimer || hasMicrophone);
    m_sleepButton->setVisible(hasSleep);
    m_sleepButton->setEnabled(hasSleep);
    m_sleepButton->setText(state.meetSe2Sleeping.value_or(false) ? tr("Wake Camera") : tr("Sleep Camera"));

    m_sleepBackgroundLabel->setVisible(hasBackground);
    m_sleepBackgroundCombo->setVisible(hasBackground);
    const bool uploading = m_controller->isMeetSe2SleepBackgroundUploading();
    m_sleepBackgroundCombo->setEnabled(!uploading);
    {
        const QSignalBlocker backgroundBlocker(m_sleepBackgroundCombo);
        constexpr int custom = V4l2Backend::kMeetSe2CustomSleepBackgroundIndex;
        const int customItem = m_sleepBackgroundCombo->findData(custom);
        if (state.meetSe2HasCustomSleepBackground && customItem < 0)
            m_sleepBackgroundCombo->addItem(tr("Custom"), custom);
        else if (!state.meetSe2HasCustomSleepBackground && customItem >= 0)
            m_sleepBackgroundCombo->removeItem(customItem);
        m_sleepBackgroundCombo->setCurrentIndex(m_sleepBackgroundCombo->findData(
            state.meetSe2SleepBackgroundIndex.value_or(-1)));
    }
    m_uploadSleepBackgroundButton->setVisible(m_controller->canUploadMeetSe2SleepBackground());
    m_uploadSleepBackgroundButton->setEnabled(!uploading);
    const QString uploadText = state.meetSe2HasCustomSleepBackground
        ? tr("Replace Custom Background…") : tr("Upload Custom Background…");
    m_uploadSleepBackgroundButton->setText(uploading ? tr("Uploading…") : uploadText);

    m_autoSleepCheckBox->setVisible(hasTimer);
    m_autoSleepTimeout->setVisible(hasTimer);
    if (hasTimer) {
        const int stored = *state.meetSe2AutoSleepSeconds;
        const qint64 magnitude = stored == 0 ? 120 : qAbs(qint64(stored));
        const int limit = state.meetSe2AutoSleepLimit;
        const int seconds = static_cast<int>(qMin<qint64>(magnitude, limit));
        if (m_autoSleepTimeoutLimit != limit || autoSleepTimeoutSeconds() != seconds) {
            m_autoSleepTimeoutLimit = limit;
            setAutoSleepTimeoutSeconds(seconds);
        }
        m_autoSleepTimeout->setToolTip(magnitude > limit
            ? tr("The camera reports %1 seconds. The editor can set up to %2 seconds.").arg(magnitude).arg(limit)
            : tr("The camera can go to sleep sooner when a video stream closes."));
        const QSignalBlocker autoSleepBlocker(m_autoSleepCheckBox);
        m_autoSleepCheckBox->setChecked(stored > 0);
    }

    m_sleepMicrophoneCheckBox->setVisible(hasMicrophone);
    m_sleepMicrophoneCheckBox->setEnabled(state.meetSe2MicrophoneEnabled == true);
    const QSignalBlocker microphoneBlocker(m_sleepMicrophoneCheckBox);
    m_sleepMicrophoneCheckBox->setChecked(state.meetSe2MicrophoneDuringSleep.value_or(false));
}

void CameraSettingsWidget::uploadSleepBackground()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Choose Sleep Background"), {},
                                                     tr("Images (*.jpg *.jpeg *.png)"));
    if (path.isEmpty())
        return;

    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage image = reader.read();
    if (image.isNull()) {
        QMessageBox::warning(this, tr("Sleep Background"), reader.errorString());
        return;
    }

    const QSize outputSize(1536, 864);
    const QImage scaled = image.scaled(outputSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage background(outputSize, QImage::Format_RGB32);
    background.fill(Qt::black);
    {
        QPainter painter(&background);
        painter.drawImage((background.width() - scaled.width()) / 2,
                          (background.height() - scaled.height()) / 2, scaled);
    }

    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    QImageWriter writer(&buffer, "jpeg");
    writer.setQuality(85);
    writer.setProgressiveScanWrite(false);
    if (!writer.write(background)) {
        QMessageBox::warning(this, tr("Sleep Background"), writer.errorString());
        return;
    }
    if (!m_controller->uploadMeetSe2SleepBackground(jpeg))
        QMessageBox::warning(this, tr("Sleep Background"), tr("The camera is unavailable for upload."));
}

void CameraSettingsWidget::setV4l2Mode(bool v4l2Only, bool hdrSupported)
{
    m_advancedGroupBox->setVisible(!v4l2Only || hdrSupported);
    m_fovRow->setVisible(!v4l2Only);
    m_faceAECheckBox->setVisible(!v4l2Only);
    m_faceFocusCheckBox->setVisible(!v4l2Only);
}

void CameraSettingsWidget::updateHDRAvailability(bool frameRateLimited, bool previewSettling)
{
    m_hdrCheckBox->setEnabled(m_controller->isConnected() && !frameRateLimited && !previewSettling);
    if (frameRateLimited)
        m_hdrCheckBox->setToolTip(tr("Select a preview format at 60 fps or below to change HDR."));
    else if (previewSettling)
        m_hdrCheckBox->setToolTip(tr("Wait for the camera to finish switching formats."));
    else
        m_hdrCheckBox->setToolTip(tr("Enhance image quality in high-contrast scenes"));
}

void CameraSettingsWidget::updateWhiteBalanceKelvinLabel(int value)
{
    if (m_whiteBalanceKelvinLabel) {
        m_whiteBalanceKelvinLabel->setText(QString::number(value) + QStringLiteral(" K"));
    }
}
