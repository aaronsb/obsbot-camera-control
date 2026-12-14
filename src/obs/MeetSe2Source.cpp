#include "MeetSe2Preview.h"
#include "V4l2Backend.h"

#include <QDir>
#include <obs-module.h>
#include <util/platform.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

OBS_DECLARE_MODULE()

namespace {

constexpr auto kReconnectDelay = std::chrono::seconds(1);

struct CameraPort {
    std::string port;
    std::string device;
};

std::vector<CameraPort> cameraPorts()
{
    std::vector<CameraPort> cameras;
    const QDir dev(QStringLiteral("/dev"));
    for (const auto &name : dev.entryList({QStringLiteral("video*")}, QDir::System)) {
        const auto device = dev.absoluteFilePath(name).toStdString();
        const auto port = V4l2Backend::meetSe2UsbPort(device);
        if (!port.empty() && V4l2Backend::findObsbotDevice(port) == device)
            cameras.push_back({port, device});
    }
    return cameras;
}

class CameraSource
{
public:
    CameraSource(obs_source_t *source, obs_data_t *settings) : m_source(source)
    {
        update(settings);
    }

    ~CameraSource() { stop(); }

    void update(obs_data_t *settings)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        const std::string port = obs_data_get_string(settings, "port");
        const auto *mode = MeetSe2Preview::findMode(QString::fromUtf8(obs_data_get_string(settings, "mode")));
        if (!mode)
            mode = &MeetSe2Preview::modes.front();
        if (port == m_port && mode == m_mode)
            return;
        stop();
        if (port != m_port)
            m_capturePort = port;
        m_port = port;
        m_mode = mode;
        if (m_visible)
            start();
    }

    void setVisible(bool visible)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (visible == m_visible)
            return;
        m_visible = visible;
        if (visible)
            start();
        else
            stop();
    }

private:
    void start()
    {
        {
            const std::lock_guard<std::mutex> lock(m_captureMutex);
            m_stopping = false;
        }
        m_captureThread = std::thread(&CameraSource::captureWhileVisible, this);
    }

    void stop()
    {
        if (!m_captureThread.joinable())
            return;
        {
            const std::lock_guard<std::mutex> lock(m_captureMutex);
            m_stopping = true;
        }
        m_captureChanged.notify_one();
        m_captureThread.join();
    }

    void captureWhileVisible()
    {
        QString lastError;
        for (;;) {
            bool receivedVideo = false;
            const auto error = captureVideo(!lastError.isEmpty(), receivedVideo);

            std::unique_lock<std::mutex> lock(m_captureMutex);
            if (m_stopping)
                return;
            if (!error.isEmpty() && (receivedVideo || error != lastError))
                blog(LOG_WARNING, "[Meet SE 2] %s Retrying.", qPrintable(error));
            lastError = error;
            if (m_captureChanged.wait_for(lock, kReconnectDelay, [this] { return m_stopping; }))
                return;
        }
    }

    QString captureVideo(bool reconnecting, bool &receivedVideo)
    {
        const auto device = m_capturePort.empty() ? V4l2Backend::findMeetSe2Device()
                                                  : V4l2Backend::findObsbotDevice(m_capturePort);
        const auto address = V4l2Backend::meetSe2UsbAddress(device);
        const auto port = V4l2Backend::meetSe2UsbPort(device);
        if (address.empty() || port.empty() || (!m_capturePort.empty() && port != m_capturePort))
            return QObject::tr("Meet SE 2 camera unavailable.");

        // Keep the auto-selected port through retries and scene changes.
        m_capturePort = port;
        bool finished = false;
        MeetSe2Preview capture(QString::fromStdString(device), QString::fromStdString(address), *m_mode,
            [this, reconnecting, &receivedVideo](const QImage &image) {
                auto rgba = image.convertToFormat(QImage::Format_RGBA8888);
                if (rgba.isNull())
                    return;
                if (reconnecting && !receivedVideo)
                    blog(LOG_INFO, "[Meet SE 2] Camera reconnected");
                receivedVideo = true;
                obs_source_frame frame{};
                frame.format = VIDEO_FORMAT_RGBA;
                frame.full_range = true;
                frame.width = rgba.width();
                frame.height = rgba.height();
                frame.linesize[0] = rgba.bytesPerLine();
                frame.data[0] = rgba.bits();
                frame.timestamp = os_gettime_ns();
                obs_source_output_video(m_source, &frame);
            });
        QObject::connect(&capture, &QThread::finished, &capture, [this, &finished] {
            {
                const std::lock_guard<std::mutex> lock(m_captureMutex);
                finished = true;
            }
            m_captureChanged.notify_one();
        }, Qt::DirectConnection);

        {
            std::unique_lock<std::mutex> lock(m_captureMutex);
            if (m_stopping)
                return {};
            capture.start();
            m_captureChanged.wait(lock, [this, &finished] { return m_stopping || finished; });
        }
        capture.requestInterruption();
        capture.wait();
        obs_source_output_video(m_source, nullptr);
        return capture.errorString();
    }

    obs_source_t *m_source;
    std::mutex m_mutex;
    std::string m_port;
    const MeetSe2Preview::Mode *m_mode = nullptr;
    bool m_visible = false;

    // Settings and the selected port are changed between capture thread runs.
    std::string m_capturePort;
    std::thread m_captureThread;
    std::mutex m_captureMutex;
    std::condition_variable m_captureChanged;
    bool m_stopping = false;
};

obs_properties_t *properties(void *)
{
    auto *props = obs_properties_create();
    auto *port = obs_properties_add_list(props, "port", "Camera", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(port, "First detected Meet SE 2", "");
    for (const auto &camera : cameraPorts())
        obs_property_list_add_string(port, camera.device.c_str(), camera.port.c_str());
    auto *mode = obs_properties_add_list(props, "mode", "Capture mode", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    for (const auto &item : MeetSe2Preview::modes) {
        const auto label = item.id().toStdString();
        obs_property_list_add_string(mode, label.c_str(), label.c_str());
    }
    return props;
}

} // namespace

bool obs_module_load()
{
    obs_source_info info{};
    info.id = "obsbot_meet_se2";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    info.get_name = [](void *) { return "OBSBOT Meet SE 2 (USB)"; };
    info.create = [](obs_data_t *settings, obs_source_t *source) -> void * { return new CameraSource(source, settings); };
    info.destroy = [](void *data) { delete static_cast<CameraSource *>(data); };
    info.show = [](void *data) { static_cast<CameraSource *>(data)->setVisible(true); };
    info.hide = [](void *data) { static_cast<CameraSource *>(data)->setVisible(false); };
    info.update = [](void *data, obs_data_t *settings) { static_cast<CameraSource *>(data)->update(settings); };
    info.get_properties = properties;
    info.get_defaults = [](obs_data_t *s) { obs_data_set_default_string(s, "mode", "1920x1080@100"); };
    obs_register_source(&info);
    return true;
}
