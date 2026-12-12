#ifndef PTZCONTROLWIDGET_H
#define PTZCONTROLWIDGET_H

#include <QWidget>
#include <QGroupBox>
#include <array>
#include "CameraController.h"

class CameraSettingsWidget;
class PresetButton;

/**
 * @brief Widget for camera preset management
 * Manages PTZ (position/zoom) presets and image quality presets
 */
class PTZControlWidget : public QWidget
{
    Q_OBJECT

public:
    explicit PTZControlWidget(CameraController *controller, QWidget *parent = nullptr);

    void setCameraSettingsWidget(CameraSettingsWidget *settingsWidget) {
        m_settingsWidget = settingsWidget;
    }
    QGroupBox *positionPresetsGroup() const { return m_positionPresetGroup; }
    QGroupBox *imagePresetsGroup() const { return m_imagePresetGroup; }

    struct PresetState {
        bool defined;
        QString name;
        double pan;
        double tilt;
        double zoom;
    };
    void recallPreset(int index);
    void applyPresetStates(const std::array<PresetState, 3> &presets);
    std::array<PresetState, 3> currentPresets() const;

    using ImagePresetState = Config::CameraSettings::ImagePreset;
    void applyImagePresetStates(const std::array<ImagePresetState, 3> &presets);
    std::array<ImagePresetState, 3> currentImagePresets() const;

signals:
    void presetUpdated(int index, double pan, double tilt, double zoom,
                       bool defined, const QString &name);
    void imagePresetUpdated(int index);

private:
    CameraController *m_controller;
    CameraSettingsWidget *m_settingsWidget;
    QGroupBox *m_positionPresetGroup;
    QGroupBox *m_imagePresetGroup;

    std::array<PresetState, 3> m_presets{};
    std::array<ImagePresetState, 3> m_imagePresets{};
    std::array<PresetButton *, 3> m_positionButtons{};
    std::array<PresetButton *, 3> m_imageButtons{};

    void updatePresetLabel(int index);
    void storePreset(int index);
    void clearPreset(int index);
    void updateImagePresetLabel(int index);
    void storeImagePreset(int index);
    void clearImagePreset(int index);
};

#endif // PTZCONTROLWIDGET_H
