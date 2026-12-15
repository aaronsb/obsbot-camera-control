#ifndef TRACKINGCONTROLWIDGET_H
#define TRACKINGCONTROLWIDGET_H

#include <QWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSlider>
#include <QLabel>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QGroupBox>
#include <QTimer>
#include <QDeadlineTimer>
#include <QSignalBlocker>
#include "CameraController.h"
#include "XYPad.h"

/**
 * @brief Widget for camera tracking control (automatic or manual PTZ)
 * Contains auto-framing toggle and manual PTZ controls (mutually exclusive)
 */
class TrackingControlWidget : public QWidget
{
    Q_OBJECT

public:
    explicit TrackingControlWidget(CameraController *controller, QWidget *parent = nullptr);

    void updateFromState(const CameraController::CameraState &state);
    void setV4l2Mode(bool v4l2Only, bool autoFramingSupported);
    void updateAutoFramingAvailability(bool frameRateLimited, bool previewSettling);
    void setMeetSe2FramingMode(MeetSe2FramingMode mode);
    MeetSe2FramingMode meetSe2FramingMode() const;
    bool isTrackingEnabled() const { return m_trackingCheckBox->isChecked(); }
    void setTrackingEnabled(bool enabled) {
        m_trackingCheckBox->blockSignals(true);
        m_trackingCheckBox->setChecked(enabled);
        m_trackingCheckBox->blockSignals(false);
    }
    void setAiMode(int mode);
    void setHumanSubMode(int subMode);
    void setAutoZoomEnabled(bool enabled);
    void setTrackSpeed(int speedMode);
    void setAudioAutoGain(bool enabled);
    int currentAiMode() const { return m_modeCombo->currentData().toInt(); }
    int currentHumanSubMode() const { return m_humanSubModeCombo->currentData().toInt(); }
    bool isAutoZoomEnabled() const { return m_autoZoomCheckBox->isChecked(); }
    int currentTrackSpeed() const { return m_speedCombo->currentData().toInt(); }
    bool isAudioAutoGainEnabled() const { return m_audioGainCheckBox->isChecked(); }
    void setMirrored(bool mirrored, bool cameraMirrorAvailable);
    bool isInvertControls() const { return m_invertControlsCheckBox->isChecked(); }

signals:
    void mirrorToggled(bool mirrored);

private slots:
    void onTrackingToggled(bool checked);
    void onModeChanged(int index);
    void onHumanSubModeChanged(int index);
    void onAutoZoomToggled(bool checked);
    void onSpeedChanged(int index);
    void onAudioGainToggled(bool checked);

    // Manual PTZ control slots
    void onXYPadChanged(float x, float y);
    void onZoomChanged(int value);
    void onFocusChanged(int value);
    void onAutoFocusToggled(bool checked);

private:
    CameraController *m_controller;
    QCheckBox *m_trackingCheckBox;
    QWidget *m_meetSe2FramingRow;
    QComboBox *m_meetSe2FramingCombo;
    QCheckBox *m_meetSe2FramingGestureCheckBox;
    QWidget *m_meetSe2ZoomGestureRow;
    QCheckBox *m_meetSe2ZoomGestureCheckBox;
    QDoubleSpinBox *m_meetSe2GestureZoomAmount;
    QComboBox *m_modeCombo;
    QComboBox *m_humanSubModeCombo;
    QCheckBox *m_autoZoomCheckBox;
    QComboBox *m_speedCombo;
    QCheckBox *m_audioGainCheckBox;
    QWidget *m_advancedContainer;
    bool m_userInitiated;  // Track if change was user-initiated
    QTimer *m_commandTimer;  // Debounce timer for command completion
    bool m_tiny2Capabilities; // flag for advanced tracking features

    // Manual PTZ controls
    XYPad *m_xyPad;
    QCheckBox *m_invertControlsCheckBox;
    QCheckBox *m_mirrorCheckBox;
    QSlider *m_zoomSlider;
    QLabel *m_zoomLabel;
    QSlider *m_focusSlider;
    QCheckBox *m_autoFocusCheckBox;
    QWidget *m_meetSe2FocusModeRow;
    QComboBox *m_meetSe2FocusModeCombo;
    // After the user changes the focus mode, status reads leave the Auto
    // checkbox alone until this runs out. The Meet 2 reports a focus mode
    // change 2-3 s late, so an earlier read would flip the checkbox back.
    // Starts expired.
    QDeadlineTimer m_autoFocusHold{0};
    QLabel *m_focusLabel;
    QLabel *m_positionLabel;
    QWidget *m_ptzContainer;

    // Unified command throttle — coalesces all manual control changes
    QTimer *m_controlThrottle;
    float m_pendingPan = 0;
    float m_pendingTilt = 0;
    int m_pendingZoom = 100;
    int m_pendingFocus = 50;
    bool m_dirtyPanTilt = false;
    bool m_dirtyZoom = false;
    bool m_dirtyFocus = false;
    void flushPendingCommands();
    void scheduleFlush();

    void updateTiny2Visibility();
    void updatePTZControlsState();
    void updateMeetSe2Gestures(const std::optional<V4l2Backend::MeetSe2GestureSettings> &settings);
    void updateMeetSe2FocusMode(std::optional<bool> faceFocus);

    QGroupBox *m_trackingGroupBox;
};

#endif // TRACKINGCONTROLWIDGET_H
