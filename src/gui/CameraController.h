#ifndef CAMERACONTROLLER_H
#define CAMERACONTROLLER_H

#include <QObject>
#include <QByteArray>
#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <QMap>
#include <memory>
#include <optional>
#include <functional>
#include <vector>
#include <dev/devs.hpp>
#include "Config.h"
#include "V4l2Backend.h"

/**
 * @brief Handles all camera communication and state management
 *
 * This class encapsulates the OBSBOT SDK and provides a clean Qt-friendly
 * interface for controlling the camera.
 */
class CameraController : public QObject
{
    Q_OBJECT

public:
    struct CameraInfo {
        QString name;
        QString serialNumber;
        QString version;
        int productType;
        bool connected;
    };

    struct CameraState {
        // Tracking
        bool autoFramingEnabled;
        MeetSe2FramingMode meetSe2FramingMode = MeetSe2FramingMode::UpperBody;
        std::optional<V4l2Backend::MeetSe2GestureSettings> meetSe2Gestures;
        int meetSe2PortraitRotation = 0;
        int aiMode;
        int aiSubMode;
        bool autoZoomEnabled;
        int trackSpeedMode;
        bool audioAutoGainEnabled;
        std::optional<V4l2Backend::MeetSe2NoiseReduction> meetSe2NoiseReduction;
        std::optional<bool> meetSe2AudioAutoGain;
        std::optional<V4l2Backend::MeetSe2RadioDistance> meetSe2RadioDistance;
        std::optional<bool> meetSe2MicrophoneEnabled;
        std::optional<bool> meetSe2HighResolutionMode;
        std::optional<bool> meetSe2AutoOrientation;
        std::optional<int> meetSe2StatusLightLevel;
        std::optional<bool> meetSe2Sleeping;
        std::optional<int> meetSe2SleepBackgroundIndex;
        bool meetSe2HasCustomSleepBackground = false;
        std::optional<int> meetSe2AutoSleepSeconds;
        int meetSe2AutoSleepLimit = V4l2Backend::kMeetSe2LegacyAutoSleepLimit;
        std::optional<bool> meetSe2MicrophoneDuringSleep;

        // PTZ
        double pan;
        double tilt;
        double zoom;

        // Image settings
        bool hdrEnabled;
        int fovMode;
        bool faceAEEnabled;
        bool faceFocusEnabled;
        std::optional<bool> meetSe2FaceFocus;
        std::optional<bool> meetSe2Mirror;
        bool autoFocusEnabled;
        int manualFocusValue;  // 0-100, motor position when in manual focus

        // Image controls
        bool brightnessAuto; // Auto mode for brightness
        int brightness;      // 0-255
        bool contrastAuto;   // Auto mode for contrast
        int contrast;        // 0-255
        bool saturationAuto; // Auto mode for saturation
        int saturation;      // 0-255
        int whiteBalance;    // 0=Auto, 1=Daylight, etc.
        int whiteBalanceKelvin; // Manual Kelvin value when white balance is manual
        std::optional<V4l2Backend::WhiteBalanceChannels> whiteBalanceChannels;
        int exposureMode = -1;
        int shutterTime = -1; // 100 microsecond units
        int powerLineFrequency = -1;
        int gain = -1;
        int sharpness = -1;
        int backlightCompensation = -1;
        std::optional<int> hue;

        // Status
        int zoomRatio;
        int devStatus;
    };

    struct ParamRange {
        int min = 0;
        int max = 0;
        int step = 1;
        int defaultValue = 0;
        bool valid = false;
    };

    explicit CameraController(QObject *parent = nullptr);
    ~CameraController();

    // Connection
    bool isConnected() const { return m_connected; }
    bool isV4l2Only() const { return m_v4l2Only; }
    bool hasV4l2HDR() const { return m_connected && m_v4l2Only && m_v4l2HdrSupported; }
    bool hasV4l2AutoFraming() const { return m_connected && m_v4l2Only && m_v4l2AutoFramingSupported; }
    bool hasMeetSe2Gestures() const {
        return hasV4l2AutoFraming() && m_currentState.meetSe2Gestures.has_value();
    }
    bool isV4l2AutoFramingSettling() const { return !m_v4l2AutoFramingSettle.hasExpired(); }
    bool isMeetSe2AutoFramingGestureSettling() const { return !m_meetSe2GestureSettle.hasExpired(); }
    void reapplyV4l2AutoFraming();
    CameraInfo getCameraInfo() const { return m_cameraInfo; }
    void connectToCamera();
    void connectV4l2(const std::string &devicePath, bool initializeWhiteBalance = true);
    void connectToCamera(const QString &devicePath);
    void disconnectFromCamera();
    QString getVideoDevicePath() const;
    QMap<QString, QString> getSerialsByDevicePath() const;

    // State
    CameraState getCurrentState();
    void pollMeetSe2Orientation();
    bool hasTiny2Capabilities() const;
    // True for models that track with a motorised gimbal (Tiny and Tail
    // families). Meet-family cameras frame by digital zoom and crop instead.
    bool hasGimbal() const;

    // Tracking controls
    bool enableAutoFraming(bool enabled);
    bool setMeetSe2FramingMode(MeetSe2FramingMode mode);
    bool setMeetSe2Gestures(const V4l2Backend::MeetSe2GestureChange &change);
    bool setAiMode(int mode, int subMode);
    bool setAutoZoom(bool enabled);
    bool setTrackSpeed(int speedMode);
    bool setAudioAutoGain(bool enabled);
    bool setMeetSe2NoiseReduction(V4l2Backend::MeetSe2NoiseReduction level);
    bool setMeetSe2AudioAutoGain(bool enabled);
    bool setMeetSe2RadioDistance(V4l2Backend::MeetSe2RadioDistance distance);
    bool setMeetSe2MicrophoneEnabled(bool enabled);
    bool setMeetSe2HighResolutionMode(bool enabled);
    bool setMeetSe2AutoOrientation(bool enabled);
    bool setMeetSe2StatusLightLevel(int level);
    bool setMeetSe2Sleeping(bool sleeping);
    bool setMeetSe2SleepBackground(int index);
    bool canUploadMeetSe2SleepBackground() const;
    bool isMeetSe2SleepBackgroundUploading() const { return m_meetSe2SleepBackgroundUploadPending; }
    bool uploadMeetSe2SleepBackground(const QByteArray &jpeg);
    bool setMeetSe2AutoSleepSeconds(int seconds);
    bool setMeetSe2MicrophoneDuringSleep(bool enabled);

    // PTZ controls
    bool setPanTilt(double pan, double tilt);
    bool adjustPan(double delta);
    bool adjustTilt(double delta);
    bool setZoom(double zoom);
    bool centerView();

    // Camera settings
    bool setHDR(bool enabled);
    bool setFOV(int fovMode);  // 0=Wide, 1=Medium, 2=Narrow
    bool setFaceAE(bool enabled);
    bool setFaceFocus(bool enabled);
    bool setMeetSe2FaceFocus(bool enabled);
    bool setMeetSe2Mirror(bool mirrored);
    bool setFocusAbsolute(int position, bool autoFocus);

    // Image controls
    void setBrightnessAuto(bool enabled) { m_currentState.brightnessAuto = enabled; }
    bool setBrightness(int value);  // 0-255
    void setContrastAuto(bool enabled) { m_currentState.contrastAuto = enabled; }
    bool setContrast(int value);    // 0-255
    void setSaturationAuto(bool enabled) { m_currentState.saturationAuto = enabled; }
    bool setSaturation(int value);  // 0-255
    bool setWhiteBalance(int mode); // 0=Auto, 1=Daylight, etc.
    bool setWhiteBalanceManual(int kelvin);
    bool setWhiteBalanceChannels(V4l2Backend::WhiteBalanceChannels channels);
    void reapplyV4l2WhiteBalance();
    bool setExposureMode(int mode);
    bool setShutterTime(int time);
    bool setPowerLineFrequency(int frequency);
    bool setGain(int gain);
    bool setSharpness(int sharpness);
    bool setBacklightCompensation(int compensation);
    bool setHue(int hue);
    bool canSetShutterTime(int exposureMode) const;
    bool canSetGain(int exposureMode) const;
    bool canSetBacklightCompensation(int exposureMode) const;

    // Configuration
    bool loadConfig(std::vector<Config::ValidationError> &errors);
    bool saveConfig();
    void applyConfigToCamera();  // Apply loaded config settings to camera
    void applyCurrentStateToCamera(const CameraState &uiState);  // Apply UI state to camera
    Config& getConfig() { return m_config; }

    // Settling state
    bool isSettling() const { return m_settlingTimer && m_settlingTimer->isActive(); }
    void beginSettling(int durationMs = 2000);  // Start settling period

    // Ranges
    ParamRange getBrightnessRange() const { return m_brightnessRange; }
    ParamRange getContrastRange() const { return m_contrastRange; }
    ParamRange getSaturationRange() const { return m_saturationRange; }
    ParamRange getWhiteBalanceKelvinRange() const { return m_whiteBalanceKelvinRange; }
    ParamRange getV4l2RedBalanceRange() const { return m_v4l2RedBalanceRange; }
    ParamRange getV4l2BlueBalanceRange() const { return m_v4l2BlueBalanceRange; }
    bool hasV4l2WhiteBalanceChannels() const {
        return m_v4l2Only && m_v4l2RedBalanceRange.valid && m_v4l2BlueBalanceRange.valid;
    }
    const std::vector<int>& getSupportedWhiteBalanceTypes() const { return m_supportedWhiteBalanceTypes; }
    const std::vector<int>& getV4l2ExposureModes() const { return m_v4l2ExposureModes; }
    const std::vector<int>& getV4l2PowerLineFrequencies() const { return m_v4l2PowerLineFrequencies; }
    ParamRange getV4l2ShutterRange() const { return m_v4l2ShutterRange; }
    ParamRange getV4l2GainRange() const { return m_v4l2GainRange; }
    ParamRange getV4l2SharpnessRange() const { return m_v4l2SharpnessRange; }
    ParamRange getV4l2BacklightCompensationRange() const { return m_v4l2BacklightCompensationRange; }
    ParamRange getV4l2HueRange() const { return m_v4l2HueRange; }

signals:
    void cameraConnected(const CameraInfo &info);
    void cameraDisconnected();
    void meetSe2HdrChanged();
    void meetSe2RestartStarted();
    void meetSe2RestartFinished(const QString &error);
    void stateChanged(const CameraState &state);
    void commandFailed(const QString &description, int errorCode);
    void configLoaded();  // Emitted after config is successfully loaded

private:
    std::shared_ptr<Device> m_device;
    bool m_connected;
    QString m_selectedDevicePath;
    std::string m_selectedMeetSe2Port;
    bool m_v4l2Only = false;
    bool m_v4l2HdrSupported = false;
    bool m_v4l2AutoFramingSupported = false;
    QDeadlineTimer m_v4l2AutoFramingSettle;
    QDeadlineTimer m_meetSe2GestureSettle;
    enum class MeetSe2RestartSetting { Microphone, HighResolutionMode };
    struct MeetSe2Restart {
        std::string usbPort;
        std::string oldAddress;
        MeetSe2RestartSetting setting;
        bool enabled;
        QDeadlineTimer deadline;
    };
    std::optional<MeetSe2Restart> m_meetSe2Restart;
    QTimer m_meetSe2RestartTimer;
    QFutureWatcher<int> m_meetSe2SleepBackgroundUpload;
    bool m_meetSe2SleepBackgroundUploadPending = false;
    struct PortraitRotationRead {
        quint64 revision;
        std::optional<int> degrees;
    };
    QFutureWatcher<PortraitRotationRead> m_portraitRotationRead;
    quint64 m_portraitRotationRevision = 0;
    bool m_portraitRotationReadPending = false;
    V4l2Backend m_v4l2;
    QTimer m_v4l2ScanTimer;
    QTimer *m_sdkGraceTimer = nullptr;  // Waits for async SDK detection before V4L2 fallback
    bool m_sdkDiscoveryStarted = false;
    bool m_sdkClosed = false;           // Devices::close() has run; the SDK is gone for this process
    int m_sdkGraceElapsedMs = 0;
    QString m_v4l2DevicePath;
    CameraInfo m_cameraInfo;
    CameraState m_currentState;
    CameraState m_cachedState;  // Cache intended state during settling
    Config m_config;
    QTimer *m_settlingTimer;  // Timer for settling period after config apply
    ParamRange m_brightnessRange;
    ParamRange m_contrastRange;
    ParamRange m_saturationRange;
    ParamRange m_whiteBalanceKelvinRange;
    ParamRange m_v4l2RedBalanceRange;
    ParamRange m_v4l2BlueBalanceRange;
    std::vector<int> m_supportedWhiteBalanceTypes;
    std::vector<int> m_v4l2ExposureModes;
    std::vector<int> m_v4l2PowerLineFrequencies;
    ParamRange m_v4l2ShutterRange;
    ParamRange m_v4l2GainRange;
    ParamRange m_v4l2SharpnessRange;
    ParamRange m_v4l2BacklightCompensationRange;
    ParamRange m_v4l2HueRange;
    int m_lastRequestedWhiteBalance;
    bool m_whiteBalanceFallbackActive;
    int m_fallbackWhiteBalanceMode;
    bool isTiny2Family() const;
    std::shared_ptr<Device> pickSdkDevice(const std::list<std::shared_ptr<Device>> &list) const;
    void connectSdkDevice(const std::shared_ptr<Device> &dev);
    void startSdkGraceThenFallback();
    bool tryConnectMeetSe2();
    void waitForV4l2Device();
    void closeSdk();
    void tryV4l2Fallback();
    bool changeMeetSe2RestartSetting(MeetSe2RestartSetting setting, bool enabled);
    void pollMeetSe2Restart();
    void finishMeetSe2Restart(const QString &error);
    void refreshV4l2ControlRanges();
    void updateV4l2ImageState();
    void restoreV4l2ExposureDependentSettings(const Config::CameraSettings &settings);
    void restoreV4l2ImageSettings();
    void updateV4l2State();

    // Helper
    bool executeCommand(const QString &description, std::function<int32_t()> command);
    bool applyAutoFraming(bool enabled, MeetSe2FramingMode mode);
    bool setV4l2AutoFraming(bool enabled, MeetSe2FramingMode mode);
    void updateState();
    void saveCurrentStateToConfig();  // Update config with current camera state
    void refreshControlRanges();
    void resetControlRanges();
    int clampToRange(int value, const ParamRange &range, int fallbackMin, int fallbackMax) const;
    int whiteBalancePresetToKelvin(int mode) const;
    bool applyManualWhiteBalance(int kelvin, int displayMode);
    bool writeV4l2ManualWhiteBalance(const QString &description, const std::function<bool()> &write);
    bool setV4l2WhiteBalanceKelvin(int kelvin, int mode);
    void rememberV4l2WhiteBalance(int mode);
    bool isWhiteBalanceTypeSupported(int mode) const;
};

#endif // CAMERACONTROLLER_H
