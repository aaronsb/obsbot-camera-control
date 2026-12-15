#include "TrackingControlWidget.h"
#include <QLabel>
#include <dev/dev.hpp>

TrackingControlWidget::TrackingControlWidget(CameraController *controller, QWidget *parent)
    : QWidget(parent)
    , m_controller(controller)
    , m_userInitiated(false)
{
    // Create debounce timer for command completion
    m_commandTimer = new QTimer(this);
    m_commandTimer->setSingleShot(true);

    // Unified throttle for all manual controls (pan/tilt, zoom, focus)
    m_controlThrottle = new QTimer(this);
    m_controlThrottle->setSingleShot(true);
    m_controlThrottle->setInterval(100);
    connect(m_controlThrottle, &QTimer::timeout, this, &TrackingControlWidget::flushPendingCommands);

    m_tiny2Capabilities = m_controller->hasTiny2Capabilities();

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 14, 8, 14);
    layout->setSpacing(14);

    m_trackingGroupBox = new QGroupBox("Face Tracking", this);
    m_trackingGroupBox->setFlat(true);
    QVBoxLayout *groupLayout = new QVBoxLayout(m_trackingGroupBox);
    groupLayout->setContentsMargins(16, 16, 16, 16);
    groupLayout->setSpacing(12);

    m_trackingCheckBox = new QCheckBox("Enable Auto-Framing", this);
    m_trackingCheckBox->setStyleSheet("font-weight: 600; font-size: 14px;");
    connect(m_trackingCheckBox, &QCheckBox::toggled, this, &TrackingControlWidget::onTrackingToggled);
    groupLayout->addWidget(m_trackingCheckBox);

    m_meetSe2FramingRow = new QWidget(m_trackingGroupBox);
    auto *framingLayout = new QHBoxLayout(m_meetSe2FramingRow);
    framingLayout->setContentsMargins(0, 0, 0, 0);
    auto *framingLabel = new QLabel(tr("Framing Mode"), m_meetSe2FramingRow);
    m_meetSe2FramingCombo = new QComboBox(m_meetSe2FramingRow);
    m_meetSe2FramingCombo->addItem(tr("Group"), static_cast<int>(MeetSe2FramingMode::Group));
    m_meetSe2FramingCombo->addItem(tr("Single Close-Up"), static_cast<int>(MeetSe2FramingMode::Single));
    m_meetSe2FramingCombo->addItem(tr("Upper Body"), static_cast<int>(MeetSe2FramingMode::UpperBody));
    framingLabel->setBuddy(m_meetSe2FramingCombo);
    framingLayout->addWidget(framingLabel);
    framingLayout->addWidget(m_meetSe2FramingCombo, 1);
    groupLayout->addWidget(m_meetSe2FramingRow);
    m_meetSe2FramingRow->hide();
    connect(m_meetSe2FramingCombo, &QComboBox::activated, this, [this]() {
        if (!m_controller->setMeetSe2FramingMode(meetSe2FramingMode()))
            setMeetSe2FramingMode(m_controller->getCurrentState().meetSe2FramingMode);
    });

    m_meetSe2FramingGestureCheckBox = new QCheckBox(tr("Enable Auto-Framing Gesture"), m_trackingGroupBox);
    groupLayout->addWidget(m_meetSe2FramingGestureCheckBox);
    m_meetSe2FramingGestureCheckBox->hide();

    m_meetSe2ZoomGestureRow = new QWidget(m_trackingGroupBox);
    auto *gestureZoomLayout = new QHBoxLayout(m_meetSe2ZoomGestureRow);
    gestureZoomLayout->setContentsMargins(0, 0, 0, 0);
    m_meetSe2ZoomGestureCheckBox = new QCheckBox(tr("Enable Zoom Gesture"), m_meetSe2ZoomGestureRow);
    m_meetSe2GestureZoomAmount = new QDoubleSpinBox(m_meetSe2ZoomGestureRow);
    m_meetSe2GestureZoomAmount->setRange(1.0, 4.0);
    m_meetSe2GestureZoomAmount->setSingleStep(0.25);
    m_meetSe2GestureZoomAmount->setSuffix(QStringLiteral("×"));
    m_meetSe2GestureZoomAmount->setAccessibleName(tr("Gesture Zoom Amount"));
    m_meetSe2GestureZoomAmount->setKeyboardTracking(false);
    gestureZoomLayout->addWidget(m_meetSe2ZoomGestureCheckBox, 1);
    gestureZoomLayout->addWidget(m_meetSe2GestureZoomAmount);
    groupLayout->addWidget(m_meetSe2ZoomGestureRow);
    m_meetSe2ZoomGestureRow->hide();

    const auto applyGestureChange = [this](const V4l2Backend::MeetSe2GestureChange &change) {
        if (!m_controller->setMeetSe2Gestures(change))
            updateMeetSe2Gestures(m_controller->getCurrentState().meetSe2Gestures);
    };
    connect(m_meetSe2FramingGestureCheckBox, &QCheckBox::toggled, this, [applyGestureChange](bool enabled) {
        V4l2Backend::MeetSe2GestureChange change;
        change.autoFraming = enabled;
        applyGestureChange(change);
    });
    connect(m_meetSe2ZoomGestureCheckBox, &QCheckBox::toggled, this, [applyGestureChange](bool enabled) {
        V4l2Backend::MeetSe2GestureChange change;
        change.zoomEnabled = enabled;
        applyGestureChange(change);
    });
    connect(m_meetSe2GestureZoomAmount, &QDoubleSpinBox::valueChanged, this, [applyGestureChange](double zoom) {
        V4l2Backend::MeetSe2GestureChange change;
        change.zoomRatio = static_cast<uint16_t>(qRound(zoom * 100.0));
        applyGestureChange(change);
    });

    // Advanced controls container (Tiny 2 family)
    m_advancedContainer = new QWidget(this);
    QVBoxLayout *advancedLayout = new QVBoxLayout(m_advancedContainer);
    advancedLayout->setContentsMargins(0, 12, 0, 0);
    advancedLayout->setSpacing(8);

    QHBoxLayout *modeLayout = new QHBoxLayout();
    QLabel *modeLabel = new QLabel("Tracking Mode", this);
    modeLabel->setStyleSheet("font-size: 11px; font-weight: 600;");
    m_modeCombo = new QComboBox(this);
    m_modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_modeCombo->addItem("Off", Device::AiWorkModeNone);
    m_modeCombo->addItem("Group", Device::AiWorkModeGroup);
    m_modeCombo->addItem("Human (Auto)", Device::AiWorkModeHuman);
    m_modeCombo->addItem("Hand Tracking", Device::AiWorkModeHand);
    m_modeCombo->addItem("Whiteboard", Device::AiWorkModeWhiteBoard);
    m_modeCombo->addItem("Desk", Device::AiWorkModeDesk);
    connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &TrackingControlWidget::onModeChanged);
    modeLayout->addWidget(modeLabel);
    modeLayout->addWidget(m_modeCombo, 1);
    advancedLayout->addLayout(modeLayout);

    QHBoxLayout *subModeLayout = new QHBoxLayout();
    QLabel *subModeLabel = new QLabel("Human Sub-Mode", this);
    subModeLabel->setStyleSheet("font-size: 11px; font-weight: 600;");
    m_humanSubModeCombo = new QComboBox(this);
    m_humanSubModeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_humanSubModeCombo->addItem("Normal", Device::AiSubModeNormal);
    m_humanSubModeCombo->addItem("Upper Body", Device::AiSubModeUpperBody);
    m_humanSubModeCombo->addItem("Close Up", Device::AiSubModeCloseUp);
    m_humanSubModeCombo->addItem("Headless", Device::AiSubModeHeadHide);
    m_humanSubModeCombo->addItem("Lower Body", Device::AiSubModeLowerBody);
    connect(m_humanSubModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &TrackingControlWidget::onHumanSubModeChanged);
    subModeLayout->addWidget(subModeLabel);
    subModeLayout->addWidget(m_humanSubModeCombo, 1);
    advancedLayout->addLayout(subModeLayout);

    m_autoZoomCheckBox = new QCheckBox("Enable AI Auto Zoom", this);
    connect(m_autoZoomCheckBox, &QCheckBox::toggled, this, &TrackingControlWidget::onAutoZoomToggled);
    m_autoZoomCheckBox->setStyleSheet("font-size: 11px;");
    advancedLayout->addWidget(m_autoZoomCheckBox);

    QHBoxLayout *speedLayout = new QHBoxLayout();
    QLabel *speedLabel = new QLabel("Tracking Speed", this);
    speedLabel->setStyleSheet("font-size: 11px; font-weight: 600;");
    m_speedCombo = new QComboBox(this);
    m_speedCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_speedCombo->addItem("Lazy", Device::AiTrackSpeedLazy);
    m_speedCombo->addItem("Slow", Device::AiTrackSpeedSlow);
    m_speedCombo->addItem("Standard", Device::AiTrackSpeedStandard);
    m_speedCombo->addItem("Fast", Device::AiTrackSpeedFast);
    m_speedCombo->addItem("Crazy", Device::AiTrackSpeedCrazy);
    m_speedCombo->addItem("Auto", Device::AiTrackSpeedAuto);
    connect(m_speedCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &TrackingControlWidget::onSpeedChanged);
    speedLayout->addWidget(speedLabel);
    speedLayout->addWidget(m_speedCombo, 1);
    advancedLayout->addLayout(speedLayout);

    m_audioGainCheckBox = new QCheckBox("Enable Audio Auto Gain", this);
    m_audioGainCheckBox->setStyleSheet("font-size: 11px;");
    connect(m_audioGainCheckBox, &QCheckBox::toggled, this, &TrackingControlWidget::onAudioGainToggled);
    advancedLayout->addWidget(m_audioGainCheckBox);

    groupLayout->addWidget(m_advancedContainer);
    updateTiny2Visibility();

    layout->addWidget(m_trackingGroupBox);

    // Manual PTZ controls; updatePTZControlsState() decides which are usable
    m_ptzContainer = new QWidget(this);
    QVBoxLayout *ptzContainerLayout = new QVBoxLayout(m_ptzContainer);
    ptzContainerLayout->setContentsMargins(0, 0, 0, 0);
    ptzContainerLayout->setSpacing(0);

    QGroupBox *ptzGroupBox = new QGroupBox("Manual Camera Control", this);
    ptzGroupBox->setFlat(true);
    QVBoxLayout *ptzGroupLayout = new QVBoxLayout(ptzGroupBox);
    ptzGroupLayout->setContentsMargins(16, 16, 16, 16);
    ptzGroupLayout->setSpacing(12);

    // Two-column layout: sliders left, XY pad right
    QHBoxLayout *columnsLayout = new QHBoxLayout();
    columnsLayout->setSpacing(16);

    // Left column: sliders and checkboxes
    QVBoxLayout *leftColumn = new QVBoxLayout();
    leftColumn->addStretch();

    // Zoom slider
    QHBoxLayout *zoomLayout = new QHBoxLayout();
    QLabel *zoomLabel = new QLabel("Zoom:", this);
    zoomLabel->setFixedWidth(40);
    zoomLayout->addWidget(zoomLabel);
    m_zoomSlider = new QSlider(Qt::Horizontal, this);
    m_zoomSlider->setMinimum(100);  // 1.00x
    m_zoomSlider->setMaximum(200);  // 2.00x
    m_zoomSlider->setValue(100);
    connect(m_zoomSlider, &QSlider::valueChanged, this, &TrackingControlWidget::onZoomChanged);
    zoomLayout->addWidget(m_zoomSlider);
    m_zoomLabel = new QLabel("1.0x", this);
    m_zoomLabel->setMinimumWidth(40);
    zoomLayout->addWidget(m_zoomLabel);
    leftColumn->addLayout(zoomLayout);

    // Focus slider
    QHBoxLayout *focusLayout = new QHBoxLayout();
    QLabel *focusLabel = new QLabel("Focus:", this);
    focusLabel->setFixedWidth(40);
    focusLayout->addWidget(focusLabel);
    m_focusSlider = new QSlider(Qt::Horizontal, this);
    m_focusSlider->setMinimum(0);
    m_focusSlider->setMaximum(100);
    m_focusSlider->setValue(50);
    connect(m_focusSlider, &QSlider::valueChanged, this, &TrackingControlWidget::onFocusChanged);
    focusLayout->addWidget(m_focusSlider);
    m_focusLabel = new QLabel("50", this);
    m_focusLabel->setMinimumWidth(40);
    focusLayout->addWidget(m_focusLabel);
    m_autoFocusCheckBox = new QCheckBox(tr("Auto"), this);
    m_autoFocusCheckBox->setChecked(true);
    connect(m_autoFocusCheckBox, &QCheckBox::toggled, this, &TrackingControlWidget::onAutoFocusToggled);
    focusLayout->addWidget(m_autoFocusCheckBox);
    m_focusSlider->setEnabled(false);
    leftColumn->addLayout(focusLayout);

    m_meetSe2FocusModeRow = new QWidget(this);
    auto *focusModeLayout = new QHBoxLayout(m_meetSe2FocusModeRow);
    focusModeLayout->setContentsMargins(0, 0, 0, 0);
    auto *focusModeLabel = new QLabel(tr("Autofocus Mode"), m_meetSe2FocusModeRow);
    m_meetSe2FocusModeCombo = new QComboBox(m_meetSe2FocusModeRow);
    m_meetSe2FocusModeCombo->setAccessibleName(tr("Autofocus Mode"));
    m_meetSe2FocusModeCombo->addItem(tr("Global"), false);
    m_meetSe2FocusModeCombo->addItem(tr("Face"), true);
    m_meetSe2FocusModeCombo->setToolTip(tr("Global uses the whole scene. Face prioritizes detected faces."));
    focusModeLabel->setBuddy(m_meetSe2FocusModeCombo);
    focusModeLayout->addWidget(focusModeLabel);
    focusModeLayout->addWidget(m_meetSe2FocusModeCombo, 1);
    leftColumn->addWidget(m_meetSe2FocusModeRow);
    m_meetSe2FocusModeRow->hide();
    connect(m_controller, &CameraController::cameraDisconnected, m_meetSe2FocusModeRow, &QWidget::hide);
    connect(m_meetSe2FocusModeCombo, &QComboBox::activated, this, [this]() {
        if (!m_controller->setMeetSe2FaceFocus(m_meetSe2FocusModeCombo->currentData().toBool()))
            updateMeetSe2FocusMode(m_controller->getCurrentState().meetSe2FaceFocus);
    });

    // Invert controls checkbox
    m_invertControlsCheckBox = new QCheckBox(tr("Invert controls"), this);
    m_invertControlsCheckBox->setStyleSheet("font-size: 10px;");
    leftColumn->addWidget(m_invertControlsCheckBox);

    m_mirrorCheckBox = new QCheckBox(tr("Mirror view"), this);
    m_mirrorCheckBox->setStyleSheet("font-size: 10px;");
    m_mirrorCheckBox->setToolTip(tr("Apply the app's Creative FX horizontal flip."));
    connect(m_mirrorCheckBox, &QCheckBox::toggled, this, &TrackingControlWidget::mirrorToggled);
    leftColumn->addWidget(m_mirrorCheckBox);

    leftColumn->addStretch();
    columnsLayout->addLayout(leftColumn, 1);

    // Right column: XY pad for pan/tilt
    m_xyPad = new XYPad(this);
    connect(m_xyPad, &XYPad::positionChanged, this, &TrackingControlWidget::onXYPadChanged);
    columnsLayout->addWidget(m_xyPad);

    ptzGroupLayout->addLayout(columnsLayout);

    // Position label (full width below both columns)
    m_positionLabel = new QLabel("Position: Pan 0.00, Tilt 0.00", this);
    m_positionLabel->setAlignment(Qt::AlignCenter);
    m_positionLabel->setStyleSheet("color: palette(mid); font-size: 11px;");
    ptzGroupLayout->addWidget(m_positionLabel);

    ptzContainerLayout->addWidget(ptzGroupBox);
    layout->addWidget(m_ptzContainer);

    // Update PTZ controls state based on auto-framing
    updatePTZControlsState();

    layout->addStretch();
}

void TrackingControlWidget::setAiMode(int mode)
{
    int idx = m_modeCombo->findData(mode);
    if (idx >= 0) {
        QSignalBlocker blocker(m_modeCombo);
        m_modeCombo->setCurrentIndex(idx);
    }
    updateTiny2Visibility();
}

void TrackingControlWidget::setMeetSe2FramingMode(MeetSe2FramingMode mode)
{
    QSignalBlocker blocker(m_meetSe2FramingCombo);
    m_meetSe2FramingCombo->setCurrentIndex(m_meetSe2FramingCombo->findData(static_cast<int>(mode)));
}

MeetSe2FramingMode TrackingControlWidget::meetSe2FramingMode() const
{
    return static_cast<MeetSe2FramingMode>(m_meetSe2FramingCombo->currentData().toInt());
}

void TrackingControlWidget::setHumanSubMode(int subMode)
{
    int idx = m_humanSubModeCombo->findData(subMode);
    if (idx >= 0) {
        QSignalBlocker blocker(m_humanSubModeCombo);
        m_humanSubModeCombo->setCurrentIndex(idx);
    }
}

void TrackingControlWidget::setAutoZoomEnabled(bool enabled)
{
    QSignalBlocker blocker(m_autoZoomCheckBox);
    m_autoZoomCheckBox->setChecked(enabled);
}

void TrackingControlWidget::setTrackSpeed(int speedMode)
{
    int idx = m_speedCombo->findData(speedMode);
    if (idx >= 0) {
        QSignalBlocker blocker(m_speedCombo);
        m_speedCombo->setCurrentIndex(idx);
    }
}

void TrackingControlWidget::setAudioAutoGain(bool enabled)
{
    QSignalBlocker blocker(m_audioGainCheckBox);
    m_audioGainCheckBox->setChecked(enabled);
}

void TrackingControlWidget::onTrackingToggled(bool checked)
{
    m_userInitiated = true;

    if (m_tiny2Capabilities) {
        int modeValue = m_modeCombo->currentData().toInt();
        if (checked && modeValue == Device::AiWorkModeNone) {
            int humanIndex = m_modeCombo->findData(Device::AiWorkModeHuman);
            if (humanIndex >= 0) {
                m_modeCombo->blockSignals(true);
                m_modeCombo->setCurrentIndex(humanIndex);
                m_modeCombo->blockSignals(false);
                modeValue = Device::AiWorkModeHuman;
            }
        }

        int subMode = m_humanSubModeCombo->currentData().toInt();
        if (modeValue != Device::AiWorkModeHuman) {
            subMode = 0;
        }

        m_controller->setAiMode(checked ? modeValue : Device::AiWorkModeNone, subMode);
    }

    if (!m_controller->enableAutoFraming(checked) && m_controller->hasV4l2AutoFraming()) {
        m_userInitiated = false;
        setTrackingEnabled(m_controller->getCurrentState().autoFramingEnabled);
        updatePTZControlsState();
        return;
    }

    // Update PTZ controls state (disable when auto-framing is on)
    updatePTZControlsState();

    m_commandTimer->start(1000);
}

void TrackingControlWidget::updateMeetSe2Gestures(const std::optional<V4l2Backend::MeetSe2GestureSettings> &settings)
{
    if (!settings)
        return;

    QSignalBlocker framingBlocker(m_meetSe2FramingGestureCheckBox);
    QSignalBlocker zoomBlocker(m_meetSe2ZoomGestureCheckBox);
    QSignalBlocker amountBlocker(m_meetSe2GestureZoomAmount);
    m_meetSe2FramingGestureCheckBox->setChecked(settings->autoFraming);
    m_meetSe2ZoomGestureCheckBox->setChecked(settings->zoomEnabled);
    const double amount = settings->zoomRatio / 100.0;
    if (m_meetSe2GestureZoomAmount->value() != amount)
        m_meetSe2GestureZoomAmount->setValue(amount);
}

void TrackingControlWidget::updateMeetSe2FocusMode(std::optional<bool> faceFocus)
{
    m_meetSe2FocusModeRow->setVisible(faceFocus.has_value());
    m_meetSe2FocusModeCombo->setEnabled(m_autoFocusCheckBox->isChecked());
    if (faceFocus) {
        const QSignalBlocker blocker(m_meetSe2FocusModeCombo);
        m_meetSe2FocusModeCombo->setCurrentIndex(m_meetSe2FocusModeCombo->findData(*faceFocus));
    }
}

void TrackingControlWidget::updateFromState(const CameraController::CameraState &state)
{
    updateMeetSe2Gestures(state.meetSe2Gestures);
    if (m_controller->hasV4l2AutoFraming()) {
        const int index = m_meetSe2FramingCombo->findData(static_cast<int>(MeetSe2FramingMode::Single));
        const QString name = state.meetSe2PortraitRotation != 0 ? tr("Single Body") : tr("Single Close-Up");
        if (m_meetSe2FramingCombo->itemText(index) != name) {
            QSignalBlocker blocker(m_meetSe2FramingCombo);
            m_meetSe2FramingCombo->setItemText(index, name);
        }
    }

    // Only update if:
    // 1. State differs from what's shown AND
    // 2. Not during user action AND
    // 3. Command completion timer has expired AND
    // 4. Camera is not settling
    // For Tiny2: aiMode determines tracking state
    // For non-Tiny2 (original Tiny): use autoFramingEnabled flag
    bool shouldBeChecked = m_tiny2Capabilities
        ? (state.aiMode != Device::AiWorkModeNone)
        : state.autoFramingEnabled;
    bool commandInFlight = m_commandTimer->isActive();
    bool isSettling = m_controller->isSettling();

    if (m_trackingCheckBox->isChecked() != shouldBeChecked && !m_userInitiated && !commandInFlight && !isSettling) {
        m_trackingCheckBox->blockSignals(true);
        m_trackingCheckBox->setChecked(shouldBeChecked);
        m_trackingCheckBox->blockSignals(false);
    }

    if (!m_userInitiated && !commandInFlight && !isSettling) {
        if (m_controller->hasV4l2AutoFraming())
            setMeetSe2FramingMode(state.meetSe2FramingMode);
        updatePTZControlsState();
    }

    bool tiny2 = m_controller->hasTiny2Capabilities();
    if (tiny2 != m_tiny2Capabilities) {
        m_tiny2Capabilities = tiny2;
        updateTiny2Visibility();
    }

    if (m_tiny2Capabilities && !m_userInitiated && !commandInFlight && !isSettling) {
        int modeIdx = m_modeCombo->findData(state.aiMode);
        if (modeIdx >= 0 && m_modeCombo->currentIndex() != modeIdx) {
            m_modeCombo->blockSignals(true);
            m_modeCombo->setCurrentIndex(modeIdx);
            m_modeCombo->blockSignals(false);
        }

        updateTiny2Visibility();

        if (state.aiMode == Device::AiWorkModeHuman) {
            int subIdx = m_humanSubModeCombo->findData(state.aiSubMode);
            if (subIdx >= 0 && m_humanSubModeCombo->currentIndex() != subIdx) {
                m_humanSubModeCombo->blockSignals(true);
                m_humanSubModeCombo->setCurrentIndex(subIdx);
                m_humanSubModeCombo->blockSignals(false);
            }
        }

        if (m_autoZoomCheckBox->isChecked() != state.autoZoomEnabled) {
            m_autoZoomCheckBox->blockSignals(true);
            m_autoZoomCheckBox->setChecked(state.autoZoomEnabled);
            m_autoZoomCheckBox->blockSignals(false);
        }

        int speedIdx = m_speedCombo->findData(state.trackSpeedMode);
        if (speedIdx >= 0 && m_speedCombo->currentIndex() != speedIdx) {
            m_speedCombo->blockSignals(true);
            m_speedCombo->setCurrentIndex(speedIdx);
            m_speedCombo->blockSignals(false);
        }

        if (m_audioGainCheckBox->isChecked() != state.audioAutoGainEnabled) {
            m_audioGainCheckBox->blockSignals(true);
            m_audioGainCheckBox->setChecked(state.audioAutoGainEnabled);
            m_audioGainCheckBox->blockSignals(false);
        }
    }

    // Sync auto focus checkbox; the slider only applies in manual focus.
    // Wait out the hold after a user change so a late status read can't undo
    // it. The controller echoes the requested mode at once, so a matching
    // state doesn't prove the camera has caught up; only the hold's end does.
    if (m_autoFocusHold.hasExpired() && !commandInFlight && !isSettling
        && m_autoFocusCheckBox->isChecked() != state.autoFocusEnabled) {
        m_autoFocusCheckBox->blockSignals(true);
        m_autoFocusCheckBox->setChecked(state.autoFocusEnabled);
        m_autoFocusCheckBox->blockSignals(false);
        m_focusSlider->setEnabled(!state.autoFocusEnabled);
    }
    updateMeetSe2FocusMode(state.meetSe2FaceFocus);

    // Sync focus slider from camera state (only when user isn't dragging)
    if (!m_focusSlider->isSliderDown() && !commandInFlight && !isSettling) {
        if (m_focusSlider->value() != state.manualFocusValue) {
            m_focusSlider->blockSignals(true);
            m_focusSlider->setValue(state.manualFocusValue);
            m_focusSlider->blockSignals(false);
            m_focusLabel->setText(QString::number(state.manualFocusValue));
        }
    }

    // Sync zoom slider from camera state (only when user isn't dragging).
    // state.zoom stays 0 until the camera reports a zoom the controller
    // understands (the Meet 2 reports zoom_ratio on another scale), so skip
    // the sync rather than show 0.00x.
    if (state.zoom >= 1.0 && !m_zoomSlider->isSliderDown() && !commandInFlight && !isSettling) {
        int zoomSliderVal = qRound(state.zoom * 100.0);
        if (m_zoomSlider->value() != zoomSliderVal) {
            m_zoomSlider->blockSignals(true);
            m_zoomSlider->setValue(zoomSliderVal);
            m_zoomSlider->blockSignals(false);
            m_zoomLabel->setText(QString("%1x").arg(state.zoom, 0, 'f', 2));
        }
    }

    // Sync XY pad and position label from camera state (skip during active drag)
    if (!m_xyPad->isDragging() && !commandInFlight && !isSettling) {
        float padX = state.pan;
        float padY = state.tilt;
        // XY pad shows control position, so invert back when invert is active
        if (m_invertControlsCheckBox->isChecked()) {
            padX = -padX;
            padY = -padY;
        }
        m_xyPad->setPosition(padX, padY);
        m_positionLabel->setText(QString("Position: Pan %1, Tilt %2")
            .arg(state.pan, 0, 'f', 2)
            .arg(state.tilt, 0, 'f', 2));
    }

    // If command completed and timer expired, we can now accept state updates
    if (!commandInFlight && m_userInitiated) {
        m_userInitiated = false;
    }
}

void TrackingControlWidget::onModeChanged(int index)
{
    Q_UNUSED(index);
    if (!m_tiny2Capabilities) return;

    int modeValue = m_modeCombo->currentData().toInt();
    m_humanSubModeCombo->setEnabled(modeValue == Device::AiWorkModeHuman);

    m_userInitiated = true;
    int subMode = m_humanSubModeCombo->currentData().toInt();
    if (modeValue != Device::AiWorkModeHuman) {
        subMode = 0;
    }

    m_controller->setAiMode(modeValue, subMode);

    bool shouldCheck = modeValue != Device::AiWorkModeNone;
    if (m_trackingCheckBox->isChecked() != shouldCheck) {
        m_trackingCheckBox->blockSignals(true);
        m_trackingCheckBox->setChecked(shouldCheck);
        m_trackingCheckBox->blockSignals(false);
    }

    m_commandTimer->start(1000);
}

void TrackingControlWidget::onHumanSubModeChanged(int index)
{
    Q_UNUSED(index);
    if (!m_tiny2Capabilities) return;

    if (m_modeCombo->currentData().toInt() != Device::AiWorkModeHuman) {
        return;
    }

    m_userInitiated = true;
    m_controller->setAiMode(Device::AiWorkModeHuman, m_humanSubModeCombo->currentData().toInt());
    m_commandTimer->start(1000);
}

void TrackingControlWidget::onAutoZoomToggled(bool checked)
{
    if (!m_tiny2Capabilities) return;
    m_userInitiated = true;
    m_controller->setAutoZoom(checked);
    updatePTZControlsState();  // AI Auto Zoom takes the zoom slider over
    m_commandTimer->start(1000);
}

void TrackingControlWidget::onSpeedChanged(int index)
{
    Q_UNUSED(index);
    if (!m_tiny2Capabilities) return;
    m_userInitiated = true;
    m_controller->setTrackSpeed(m_speedCombo->currentData().toInt());
    m_commandTimer->start(1000);
}

void TrackingControlWidget::onAudioGainToggled(bool checked)
{
    if (!m_tiny2Capabilities) return;
    m_userInitiated = true;
    m_controller->setAudioAutoGain(checked);
    m_commandTimer->start(1000);
}

void TrackingControlWidget::updateTiny2Visibility()
{
    if (!m_advancedContainer) {
        return;
    }

    m_advancedContainer->setVisible(m_tiny2Capabilities);
    m_humanSubModeCombo->setEnabled(m_tiny2Capabilities && m_modeCombo->currentData().toInt() == Device::AiWorkModeHuman);
}

void TrackingControlWidget::updatePTZControlsState()
{
    const bool tracking = m_trackingCheckBox->isChecked();

    // Manual pan/tilt fights the tracker, so the pad is off while tracking.
    m_xyPad->setEnabled(!tracking);
    m_positionLabel->setEnabled(!tracking);

    // Zoom stays usable while a gimbal camera tracks: the gimbal follows the
    // subject and zoom is independent, unless the camera's AI Auto Zoom is
    // driving zoom itself. Cameras without a gimbal (Meet family) frame by
    // digital zoom and crop, so a manual zoom would fight the framing.
    const bool zoomUsable = !tracking
        || (m_controller->hasGimbal() && !m_autoZoomCheckBox->isChecked());
    m_zoomSlider->setEnabled(zoomUsable);
    m_zoomLabel->setEnabled(zoomUsable);

    // Focus follows its own Auto checkbox, independent of tracking.
}

void TrackingControlWidget::flushPendingCommands()
{
    if (m_dirtyPanTilt) {
        m_controller->setPanTilt(m_pendingPan, m_pendingTilt);
        m_dirtyPanTilt = false;
    }
    if (m_dirtyZoom) {
        m_controller->setZoom(m_pendingZoom / 100.0);
        m_dirtyZoom = false;
    }
    if (m_dirtyFocus) {
        m_controller->setFocusAbsolute(m_pendingFocus, false);
        m_dirtyFocus = false;
        m_autoFocusHold.setRemainingTime(5000);
    }
}

void TrackingControlWidget::scheduleFlush()
{
    // First change fires immediately, subsequent ones coalesce at 100ms
    if (!m_controlThrottle->isActive()) {
        flushPendingCommands();
        m_controlThrottle->start();
    }
}

void TrackingControlWidget::onXYPadChanged(float x, float y)
{
    if (m_invertControlsCheckBox->isChecked()) {
        x = -x;
        y = -y;
    }

    m_pendingPan = x;
    m_pendingTilt = y;
    m_dirtyPanTilt = true;

    m_positionLabel->setText(QString("Position: Pan %1, Tilt %2")
        .arg(x, 0, 'f', 2)
        .arg(y, 0, 'f', 2));

    scheduleFlush();
}

void TrackingControlWidget::onZoomChanged(int value)
{
    m_pendingZoom = value;
    m_dirtyZoom = true;
    m_zoomLabel->setText(QString("%1x").arg(value / 100.0, 0, 'f', 2));
    scheduleFlush();
}

void TrackingControlWidget::onFocusChanged(int value)
{
    m_pendingFocus = value;
    m_dirtyFocus = true;
    m_focusLabel->setText(QString::number(value));
    scheduleFlush();
}

void TrackingControlWidget::onAutoFocusToggled(bool checked)
{
    m_focusSlider->setEnabled(!checked);
    // Drop a queued manual focus so it can't switch auto focus back off
    m_dirtyFocus = false;
    m_userInitiated = true;
    // Pass the slider position either way so it is kept for manual mode
    m_controller->setFocusAbsolute(m_focusSlider->value(), checked);
    m_autoFocusHold.setRemainingTime(5000);
    m_commandTimer->start(1000);
}

void TrackingControlWidget::setV4l2Mode(bool v4l2Only, bool autoFramingSupported)
{
    m_trackingGroupBox->setVisible(!v4l2Only || autoFramingSupported);
    m_meetSe2FramingRow->setVisible(autoFramingSupported);
}

void TrackingControlWidget::updateAutoFramingAvailability(bool frameRateLimited, bool previewSettling)
{
    const bool enabled = !frameRateLimited && !previewSettling;
    m_trackingCheckBox->setEnabled(enabled);
    m_meetSe2FramingCombo->setEnabled(enabled);
    const bool hasGestures = m_controller->hasMeetSe2Gestures();
    const bool gestureSettling = m_controller->isMeetSe2AutoFramingGestureSettling();
    const bool canChangeGestures = enabled && !gestureSettling;
    m_meetSe2FramingGestureCheckBox->setVisible(hasGestures);
    m_meetSe2ZoomGestureRow->setVisible(hasGestures);
    m_meetSe2FramingGestureCheckBox->setEnabled(canChangeGestures);
    m_meetSe2ZoomGestureCheckBox->setEnabled(canChangeGestures);
    m_meetSe2GestureZoomAmount->setEnabled(canChangeGestures && m_meetSe2ZoomGestureCheckBox->isChecked());
    QString tooltip;
    if (frameRateLimited)
        tooltip = tr("Select a standard preview format to change auto-framing.");
    else if (previewSettling)
        tooltip = tr("Wait for the camera to finish applying settings.");
    m_trackingCheckBox->setToolTip(tooltip);
    m_meetSe2FramingCombo->setToolTip(tooltip);
    if (frameRateLimited)
        tooltip = tr("Select a standard preview format to change gesture settings.");
    else if (gestureSettling)
        tooltip = tr("Wait for the camera to finish applying settings.");
    m_meetSe2FramingGestureCheckBox->setToolTip(tooltip.isEmpty()
        ? tr("Raise an open palm beside your face to turn auto-framing on or off.") : tooltip);
    m_meetSe2ZoomGestureCheckBox->setToolTip(tooltip.isEmpty()
        ? tr("Make an L with your thumb and index finger to toggle zoom when auto-framing is off.") : tooltip);
    m_meetSe2GestureZoomAmount->setToolTip(tooltip.isEmpty() ? tr("Gesture zoom amount") : tooltip);
}

void TrackingControlWidget::setMirrored(bool mirrored, bool cameraMirrorAvailable)
{
    const QSignalBlocker blocker(m_mirrorCheckBox);
    m_mirrorCheckBox->setText(cameraMirrorAvailable ? tr("Mirror camera output") : tr("Mirror view"));
    m_mirrorCheckBox->setToolTip(cameraMirrorAvailable ? tr("Flip the video the camera sends to all apps.")
                                                       : tr("Apply the app's Creative FX horizontal flip."));
    m_mirrorCheckBox->setChecked(mirrored);
}
