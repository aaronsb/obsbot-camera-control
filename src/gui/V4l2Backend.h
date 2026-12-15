#ifndef V4L2BACKEND_H
#define V4L2BACKEND_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <linux/videodev2.h>
#include "MeetSe2FramingMode.h"

class V4l2Backend
{
public:
    struct ControlRange {
        int min = 0;
        int max = 0;
        int step = 1;
        int defaultValue = 0;
        bool valid = false;
        bool writable = false;
    };

    V4l2Backend();
    ~V4l2Backend();

    bool open(const std::string &devicePath);
    void close();
    bool isOpen() const { return m_configured; }
    std::string devicePath() const { return m_devicePath; }

    static std::string findObsbotDevice(const std::string &meetSe2Port = {});
    static std::string findMeetSe2Device(const std::string &requestedPath = {});
    static std::string findOtherObsbotDevice();
    static std::string meetSe2UsbPort(const std::string &devicePath);
    static std::string meetSe2UsbAddress(const std::string &devicePath);
    std::string cardName() const;

    int getControl(uint32_t id);
    std::optional<int> getControlValue(uint32_t id);
    bool setControl(uint32_t id, int value);
    ControlRange queryRange(uint32_t id);
    std::vector<int> queryMenuValues(uint32_t id);

    bool setBrightness(int value);
    int getBrightness();
    ControlRange getBrightnessRange();

    bool setContrast(int value);
    int getContrast();
    ControlRange getContrastRange();

    bool setSaturation(int value);
    int getSaturation();
    ControlRange getSaturationRange();

    bool setWhiteBalanceAuto(bool enabled);
    bool getWhiteBalanceAuto();
    bool setWhiteBalanceTemperature(int kelvin);
    int getWhiteBalanceTemperature();
    ControlRange getWhiteBalanceTemperatureRange();
    struct WhiteBalanceChannels {
        int red;
        int blue;
    };
    std::optional<WhiteBalanceChannels> getWhiteBalanceChannels() const;
    bool setWhiteBalanceChannels(WhiteBalanceChannels channels) const;

    bool setPanAbsolute(int value);
    int getPanAbsolute();
    ControlRange getPanRange();

    bool setTiltAbsolute(int value);
    int getTiltAbsolute();
    ControlRange getTiltRange();

    bool setZoomAbsolute(int value);
    int getZoomAbsolute();
    ControlRange getZoomRange();

    bool setAutoExposure(bool automatic);
    bool setExposureAbsolute(int value);

    bool setAutoFocus(bool enabled);
    bool getAutoFocus();
    bool setFocusAbsolute(int value);
    int getFocusAbsolute();

    struct MeetSe2GestureSettings {
        bool autoFraming;
        uint8_t framingMode;
        bool zoomEnabled;
        uint16_t zoomRatio;

        bool operator==(const MeetSe2GestureSettings &other) const {
            return autoFraming == other.autoFraming && framingMode == other.framingMode &&
                   zoomEnabled == other.zoomEnabled && zoomRatio == other.zoomRatio;
        }
    };

    struct MeetSe2GestureChange {
        std::optional<bool> autoFraming;
        std::optional<bool> zoomEnabled;
        std::optional<uint16_t> zoomRatio;
    };

    enum class MeetSe2NoiseReduction : uint8_t {
        Off = 0,
        Weak = 1,
        Medium = 2,
        Strong = 3
    };

    enum class MeetSe2RadioDistance : uint8_t {
        Close = 0,
        Standard = 1,
        Far = 2
    };

    struct MeetSe2Controls {
        std::optional<bool> hdr;
        std::optional<bool> faceFocus;
        std::optional<bool> mirror;
        std::optional<bool> autoFraming;
        std::optional<MeetSe2FramingMode> framingMode;
        std::optional<int> portraitRotation;
        std::optional<MeetSe2GestureSettings> gestures;
        std::optional<MeetSe2NoiseReduction> noiseReduction;
        std::optional<bool> audioAutoGain;
        std::optional<MeetSe2RadioDistance> radioDistance;
        std::optional<bool> microphoneEnabled;
        std::optional<int> statusLightLevel;
        std::optional<bool> sleeping;
        std::optional<int> sleepBackgroundIndex;
        bool hasCustomSleepBackground = false;
        std::optional<int> autoSleepSeconds;
        std::optional<bool> microphoneDuringSleep;
    };

    MeetSe2Controls getMeetSe2Controls() const;
    std::string getMeetSe2FirmwareVersion() const;
    std::optional<bool> getMeetSe2HighResolutionMode() const;
    std::optional<bool> getMeetSe2AutoOrientation() const;
    static constexpr int kMeetSe2LegacyAutoSleepLimit = 32767;
    static constexpr int kMeetSe2AutoSleepLimit = 65535;
    static constexpr int kMeetSe2CustomSleepBackgroundIndex = 3;
    std::optional<int> getMeetSe2WideAutoSleepSeconds() const;
    int setMeetSe2HDR(bool enabled) const;
    int setMeetSe2FaceFocus(bool enabled) const;
    int setMeetSe2Mirror(bool mirrored) const;
    int setMeetSe2HighResolutionMode(bool enabled) const;
    int setMeetSe2AutoOrientation(bool enabled) const;
    int setMeetSe2AutoFraming(std::optional<MeetSe2FramingMode> mode) const;
    int updateMeetSe2Gestures(const MeetSe2GestureChange &change, MeetSe2GestureSettings &requested) const;
    int setMeetSe2NoiseReduction(MeetSe2NoiseReduction level) const;
    int setMeetSe2AudioAutoGain(bool enabled) const;
    int setMeetSe2RadioDistance(MeetSe2RadioDistance distance) const;
    int setMeetSe2MicrophoneEnabled(bool enabled) const;
    int setMeetSe2StatusLightLevel(int level) const;
    int setMeetSe2Sleeping(bool sleeping) const;
    int setMeetSe2SleepBackground(int index) const;
    int uploadMeetSe2SleepBackground(const uint8_t *jpeg, size_t size) const;
    int setMeetSe2AutoSleepSeconds(int seconds, bool wideTimer) const;
    int setMeetSe2MicrophoneDuringSleep(bool enabled) const;

private:
    bool m_configured = false;
    std::string m_devicePath;
    int openDevice() const;
    enum class CaptureDeviceType { AnyObsbot, MeetSe2, OtherObsbot };
    static std::string findCaptureDevice(CaptureDeviceType type, const std::string &meetSe2Port = {});
    std::optional<bool> getMeetSe2FramedFlag(uint16_t commandId, uint16_t dataLength) const;
    int setMeetSe2ByteControl(uint8_t opcode, uint8_t value) const;
    bool queryWhiteBalanceChannels(unsigned long request, WhiteBalanceChannels &channels) const;
};

#endif // V4L2BACKEND_H
