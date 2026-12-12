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
    settings.globalShortcuts = true;
    settings.faceTracking = true;
    settings.focus = -1;
    settings.brightness = 42;
    settings.contrast = 53;
    settings.saturation = 64;
    settings.presets[0] = {true, "Face", 0, 0, 1.15};
    settings.presets[1] = {true, "Desk", 0, 0, 1.00};
    settings.presets[2] = {true, "Closeup", 0, 0, 1.25};
    initial.setSettings(settings);
    if (!initial.save()) return 1;

    // Preview format discovery can finish before the SDK connects.
    CameraController controller;
    std::vector<Config::ValidationError> errors;
    if (!controller.loadConfig(errors)) return 1;
    auto updated = controller.getConfig().getSettings();
    updated.previewFormat = "1920x1080@60";
    controller.getConfig().setSettings(updated);
    if (!controller.saveConfig()) return 1;

    Config reloaded;
    if (!reloaded.load(errors)) return 1;
    const auto saved = reloaded.getSettings();
    if (!saved.globalShortcuts || saved.previewFormat != updated.previewFormat || !saved.faceTracking ||
        saved.focus != -1 || saved.brightness != 42 || saved.contrast != 53 ||
        saved.saturation != 64) {
        std::cerr << "Saving the preview format changed the camera settings\n";
        return 1;
    }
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
