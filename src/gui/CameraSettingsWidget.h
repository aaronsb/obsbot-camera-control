#ifndef CAMERASETTINGSWIDGET_H
#define CAMERASETTINGSWIDGET_H

#include <QWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QSlider>
#include <QTimer>
#include <algorithm>
#include "CameraController.h"

/**
 * @brief Advanced camera settings (HDR, FOV, Focus, etc.)
 * Shown in: Expert mode only
 */
class CameraSettingsWidget : public QWidget
{
    Q_OBJECT

public:
    explicit CameraSettingsWidget(CameraController *controller, QWidget *parent = nullptr);

    void updateFromState(const CameraController::CameraState &state);
    void setV4l2Mode(bool v4l2Only);
    void insertWidgetAt(int index, QWidget *widget);
    QWidget *moreGroup() const { return m_tiny4kDeviceGroup; }

    // Getters for current UI state
    bool isHDREnabled() const { return m_hdrCheckBox->isChecked(); }
    int getFOVMode() const { return m_fovComboBox->currentIndex(); }
    bool isFaceAEEnabled() const { return m_faceAECheckBox->isChecked(); }
    bool isBrightnessAuto() const { return false; }
    int getBrightness() const { return m_brightnessSlider->value(); }
    bool isContrastAuto() const { return false; }
    int getContrast() const { return m_contrastSlider->value(); }
    bool isSaturationAuto() const { return false; }
    int getSaturation() const { return m_saturationSlider->value(); }
    int getHue() const { return m_hueSlider->value(); }
    int getSharpness() const { return m_sharpnessSlider->value(); }
    int getAntiFlicker() const { return m_antiFlickerComboBox->currentData().toInt(); }
    int getWhiteBalance() const { return m_whiteBalanceComboBox->currentData().toInt(); }
    int getWhiteBalanceKelvin() const { return m_whiteBalanceKelvinSlider->value(); }

    // Setters for initializing from config
    void setHDREnabled(bool enabled) {
        m_hdrCheckBox->blockSignals(true);
        m_hdrCheckBox->setChecked(enabled);
        m_hdrCheckBox->blockSignals(false);
    }
    void setFOVMode(int mode) {
        m_fovComboBox->blockSignals(true);
        m_fovComboBox->setCurrentIndex(mode);
        m_fovComboBox->blockSignals(false);
    }
    void setFaceAEEnabled(bool enabled) {
        m_faceAECheckBox->blockSignals(true);
        m_faceAECheckBox->setChecked(enabled);
        m_faceAECheckBox->blockSignals(false);
    }
    void setBrightnessAuto(bool enabled) {
        Q_UNUSED(enabled);
        m_brightnessAutoCheckBox->blockSignals(true);
        m_brightnessAutoCheckBox->setChecked(false);
        m_brightnessAutoCheckBox->blockSignals(false);
        m_brightnessSlider->setEnabled(true);
    }
    void setBrightness(int value) {
        m_brightnessSlider->blockSignals(true);
        m_brightnessSlider->setValue(value);
        m_brightnessSlider->blockSignals(false);
    }
    void setContrastAuto(bool enabled) {
        Q_UNUSED(enabled);
        m_contrastAutoCheckBox->blockSignals(true);
        m_contrastAutoCheckBox->setChecked(false);
        m_contrastAutoCheckBox->blockSignals(false);
        m_contrastSlider->setEnabled(true);
    }
    void setContrast(int value) {
        m_contrastSlider->blockSignals(true);
        m_contrastSlider->setValue(value);
        m_contrastSlider->blockSignals(false);
    }
    void setSaturationAuto(bool enabled) {
        Q_UNUSED(enabled);
        m_saturationAutoCheckBox->blockSignals(true);
        m_saturationAutoCheckBox->setChecked(false);
        m_saturationAutoCheckBox->blockSignals(false);
        m_saturationSlider->setEnabled(true);
    }
    void setSaturation(int value) {
        m_saturationSlider->blockSignals(true);
        m_saturationSlider->setValue(value);
        m_saturationSlider->blockSignals(false);
    }
    void setHue(int value) {
        m_hueSlider->blockSignals(true);
        m_hueSlider->setValue(value);
        m_hueSlider->blockSignals(false);
    }
    void setSharpness(int value) {
        m_sharpnessSlider->blockSignals(true);
        m_sharpnessSlider->setValue(value);
        m_sharpnessSlider->blockSignals(false);
    }
    void setAntiFlicker(int value) {
        int index = m_antiFlickerComboBox->findData(value);
        if (index >= 0) {
            m_antiFlickerComboBox->blockSignals(true);
            m_antiFlickerComboBox->setCurrentIndex(index);
            m_antiFlickerComboBox->blockSignals(false);
        }
    }
    void setWhiteBalance(int value) {
        m_whiteBalanceComboBox->blockSignals(true);
        int index = m_whiteBalanceComboBox->findData(value);
        if (index >= 0) {
            m_whiteBalanceComboBox->setCurrentIndex(index);
        }
        m_whiteBalanceComboBox->blockSignals(false);
        applyControlRanges();
        updateWhiteBalanceControls(value);
    }
    void setWhiteBalanceKelvin(int kelvin) {
        m_whiteBalanceKelvinSlider->blockSignals(true);
        int clamped = std::clamp(kelvin, m_whiteBalanceKelvinSlider->minimum(), m_whiteBalanceKelvinSlider->maximum());
        m_whiteBalanceKelvinSlider->setValue(clamped);
        m_whiteBalanceKelvinSlider->blockSignals(false);
        updateWhiteBalanceKelvinLabel(clamped);
    }

private slots:
    void onHDRToggled(bool checked);
    void onFOVChanged(int index);
    void onFaceAEToggled(bool checked);
    void onExposureAutoToggled(bool checked);
    void onExposureChanged(int index);
    void onAntiFlickerChanged(int index);
    void onBrightnessAutoToggled(bool checked);
    void onBrightnessChanged(int value);
    void onContrastAutoToggled(bool checked);
    void onContrastChanged(int value);
    void onSaturationAutoToggled(bool checked);
    void onSaturationChanged(int value);
    void onHueChanged(int value);
    void onSharpnessChanged(int value);
    void onWhiteBalanceChanged(int index);
    void onWhiteBalanceKelvinChanged(int value);

private:
    CameraController *m_controller;

    QCheckBox *m_hdrCheckBox;
    QComboBox *m_fovComboBox;
    QCheckBox *m_faceAECheckBox;
    QCheckBox *m_exposureAutoCheckBox;
    QPushButton *m_enableAutoExposure;
    QLabel *m_autoExposureNotice;
    bool m_autoExposureRequested = false;
    QLabel *m_exposureLabel;
    QComboBox *m_exposureComboBox;
    QComboBox *m_antiFlickerComboBox;

    // Image controls
    QCheckBox *m_brightnessAutoCheckBox;
    QSlider *m_brightnessSlider;
    QCheckBox *m_contrastAutoCheckBox;
    QSlider *m_contrastSlider;
    QCheckBox *m_saturationAutoCheckBox;
    QSlider *m_saturationSlider;
    QSlider *m_hueSlider;
    QSlider *m_sharpnessSlider;
    QComboBox *m_whiteBalanceComboBox;
    QSlider *m_whiteBalanceKelvinSlider;
    QLabel *m_whiteBalanceKelvinLabel;

    bool m_userInitiated;  // Track if change was user-initiated
    QTimer *m_commandTimer;  // Debounce timer for command completion
    bool m_brightnessRangeApplied = false;
    bool m_contrastRangeApplied = false;
    bool m_saturationRangeApplied = false;
    bool m_hueRangeApplied = false;
    bool m_sharpnessRangeApplied = false;
    bool m_whiteBalanceRangeApplied = false;

    void applyControlRanges();
    void updateWhiteBalanceControls(int mode);
    void updateWhiteBalanceKelvinLabel(int value);

    QGroupBox *m_advancedGroupBox;
    QGroupBox *m_exposureGroupBox;
    QGroupBox *m_whiteBalanceGroupBox;
    QGroupBox *m_imageGroupBox;
    QWidget *m_tiny4kDeviceGroup;
    QSpinBox *m_sleepTimeout;
    QCheckBox *m_sleepMicrophone;
    QCheckBox *m_noiseReduction;
    QCheckBox *m_gestureTracking;
    QCheckBox *m_gestureZoom;
    QDoubleSpinBox *m_gestureZoomFactor;
    QComboBox *m_screenMode;
    QCheckBox *m_hardwareMirror;
    bool m_portrait = false;
    QSlider *m_gainSlider;
    QSlider *m_backlightSlider;
    int m_lastGain = 0;
    int m_lastBacklight = 0;
    QWidget *m_gainRow;
    QWidget *m_backlightRow;
    bool m_gainRangeApplied = false;
    bool m_backlightRangeApplied = false;
};

#endif // CAMERASETTINGSWIDGET_H
