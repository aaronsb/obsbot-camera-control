#include "CameraController.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid() || !qputenv("XDG_CONFIG_HOME", directory.path().toUtf8()))
        return 1;

    Config initial;
    auto settings = initial.getSettings();
    if (settings.globalShortcuts) return 1;
    if (settings.gimbalSpeed != 90) return 1;
    settings.gimbalSpeed = 35;
    settings.globalShortcuts = true;
    settings.trackingStyle = Device::AiVTrackHeadroom;
    settings.faceTracking = true;
    settings.focus = -1;
    settings.brightness = 42;
    settings.contrast = 53;
    settings.saturation = 64;
    settings.presets[0] = {true, "Face", 0, 0, 1.15};
    settings.presets[1] = {true, "Desk", 0, 0, 1.00};
    settings.presets[2] = {true, "Closeup", 0, 0, 1.25};
    settings.portraitPresets[0] = {true, "Vertical #1", 0.3, -0.5, 1.08};
    settings.imagePresets[1] = {true, "Desk #2", true, 2, false, true, 42, 51, 67, 255, 4300};
    initial.setSettings(settings);
    if (!initial.save()) return 1;

    // Preview format discovery can finish before the SDK connects.
    CameraController controller;
    std::vector<Config::ValidationError> errors;
    if (!controller.loadConfig(errors)) return 1;
    if (controller.setTrackingStyle(Device::AiVTrackStandard)) return 1;
    auto updated = controller.getConfig().getSettings();
    updated.previewFormat = "1920x1080@60";
    controller.getConfig().setSettings(updated);
    if (!controller.saveConfig()) return 1;

    Config reloaded;
    if (!reloaded.load(errors)) return 1;
    const auto saved = reloaded.getSettings();
    if (saved.gimbalSpeed != 35) return 1;
    if (saved.trackingStyle != Device::AiVTrackHeadroom) return 1;
    if (!saved.globalShortcuts || saved.previewFormat != updated.previewFormat || !saved.faceTracking ||
        saved.focus != -1 || saved.brightness != 42 || saved.contrast != 53 ||
        saved.saturation != 64) {
        std::cerr << "Saving the preview format changed the camera settings\n";
        return 1;
    }
    const auto &portrait = saved.portraitPresets[0];
    if (!portrait.defined || portrait.name != "Vertical #1" || portrait.pan != 0.3 ||
        portrait.tilt != -0.5 || portrait.zoom != 1.08 || saved.portraitPresets[1].defined ||
        saved.presets[0].name != "Face") return 1;
    const auto &image = saved.imagePresets[1];
    if (saved.imagePresets[0].defined || !image.defined || image.name != "Desk #2" ||
        !image.hdrEnabled || image.fovMode != 2 || image.faceAE || !image.faceFocus ||
        image.brightness != 42 || image.contrast != 51 || image.saturation != 67 ||
        image.whiteBalance != 255 || image.whiteBalanceKelvin != 4300) return 1;
    if (!qFuzzyCompare(CameraController::tiny4kMagnification(1.08), 1.24) ||
        !qFuzzyCompare(CameraController::tiny4kMagnification(1.15), 1.45) ||
        CameraController::tiny4kMagnification(1.25) != 1.75 ||
        CameraController::tiny4kMagnification(2.0) != 4.0) return 1;
    // Tiny 4K native fields of view and custom zoom use different SDK commands.
    const auto &presets = saved.presets;
    if (CameraController::originalTinyFovForZoom(presets[0].zoom) != Device::FovType65 ||
        CameraController::originalTinyFovForZoom(presets[1].zoom) != Device::FovType86 ||
        CameraController::originalTinyFovForZoom(presets[2].zoom) != Device::FovTypeNull ||
        presets[2].zoom != 1.25 ||
        CameraController::originalTinyFovForZoom(1.05) != Device::FovType78) {
        std::cerr << "Incorrect Tiny preset framing\n";
        return 1;
    }
    return 0;
}
