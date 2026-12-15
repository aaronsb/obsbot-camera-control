#include "MeetSe2Preview.h"
#include "V4l2Backend.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QMutexLocker>
#include <QtEndian>
#include <array>
#include <cerrno>
#include <cstring>
#include <linux/usbdevice_fs.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <utility>

namespace {

constexpr unsigned kStreamInterface = 1;
constexpr unsigned kStreamEndpoint = 0x82;
constexpr unsigned kProbe = 0x0100;
constexpr unsigned kCommit = 0x0200;
constexpr unsigned kGetCur = 0x81;
constexpr unsigned kGetMin = 0x82;
constexpr unsigned kSetCur = 0x01;
constexpr quint32 kInterval100Fps = 100000; // UVC intervals are in 100 ns units.
constexpr int kMaxFrameBytes = 4 * 1024 * 1024;
constexpr int kFrameTimeoutMs = 6000;
using StreamControl = std::array<unsigned char, 26>;

QString usbError()
{
    return QString::fromLocal8Bit(std::strerror(errno));
}

bool is100Fps(const StreamControl &control)
{
    return control[2] == 1 && control[3] == 1 &&
           qFromLittleEndian<quint32>(control.data() + 4) == kInterval100Fps;
}

bool streamControl(int fd, unsigned request, unsigned selector, StreamControl &control)
{
    usbdevfs_ctrltransfer transfer{};
    transfer.bRequestType = request == kSetCur ? 0x21 : 0xa1;
    transfer.bRequest = request;
    transfer.wValue = selector;
    transfer.wIndex = kStreamInterface;
    transfer.wLength = control.size();
    transfer.timeout = 1000;
    transfer.data = control.data();
    return ioctl(fd, USBDEVFS_CONTROL, &transfer) == static_cast<int>(control.size());
}

class StreamingInterface
{
public:
    explicit StreamingInterface(int fd) : m_fd(fd) {}

    bool claim()
    {
        usbdevfs_disconnect_claim request{};
        request.interface = kStreamInterface;
        request.flags = USBDEVFS_DISCONNECT_CLAIM_IF_DRIVER;
        std::strcpy(request.driver, "uvcvideo");
        m_claimed = ioctl(m_fd, USBDEVFS_DISCONNECT_CLAIM, &request) == 0;
        return m_claimed;
    }

    ~StreamingInterface()
    {
        if (!m_claimed)
            return;

        // Stop the USB stream before handing the interface back to uvcvideo.
        usbdevfs_setinterface alternateSetting{kStreamInterface, 0};
        ioctl(m_fd, USBDEVFS_SETINTERFACE, &alternateSetting);
        unsigned streamInterface = kStreamInterface;
        ioctl(m_fd, USBDEVFS_RELEASEINTERFACE, &streamInterface);
        usbdevfs_ioctl rebind{static_cast<int>(kStreamInterface), static_cast<int>(USBDEVFS_CONNECT), nullptr};
        if (ioctl(m_fd, USBDEVFS_IOCTL, &rebind) < 0 && errno != ENODEV && errno != EBUSY)
            qWarning() << "Could not rebind the USB streaming driver:" << usbError();
    }

private:
    int m_fd;
    bool m_claimed = false;
};

} // namespace

const std::array<MeetSe2Preview::Mode, 3> MeetSe2Preview::modes{{
    {{1920, 1080}, 100, 1},
    {{1280, 720}, 120, 2},
    {{1280, 720}, 150, 2}
}};

QString MeetSe2Preview::Mode::id() const
{
    return QStringLiteral("%1x%2@%3").arg(size.width()).arg(size.height()).arg(fps);
}

const MeetSe2Preview::Mode *MeetSe2Preview::findMode(const QString &id)
{
    for (const auto &mode : modes) {
        if (mode.id() == id)
            return &mode;
    }
    return nullptr;
}

MeetSe2Preview::MeetSe2Preview(QString videoDevicePath, QString usbAddress, Mode mode,
                               std::function<void(const QImage &)> frameHandler)
    : m_videoDevicePath(std::move(videoDevicePath))
    , m_usbAddress(std::move(usbAddress))
    , m_mode(mode)
    , m_frameHandler(std::move(frameHandler))
{
}

QImage MeetSe2Preview::takeFrame()
{
    const QMutexLocker lock(&m_frameMutex);
    return std::exchange(m_latestFrame, {});
}

void MeetSe2Preview::run()
{
    m_error = capture();
}

QString MeetSe2Preview::capture()
{
    // Check for an active V4L2 stream before taking its USB interface.
    QFile video(m_videoDevicePath);
    if (!video.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        return tr("Could not open the camera: %1").arg(video.errorString());
    v4l2_requestbuffers buffers{};
    buffers.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffers.memory = V4L2_MEMORY_MMAP;
    if (ioctl(video.handle(), VIDIOC_REQBUFS, &buffers) < 0)
        return tr("Could not reserve the camera for high-speed capture: %1").arg(usbError());
    video.close();

    if (V4l2Backend::meetSe2UsbAddress(m_videoDevicePath.toStdString()) != m_usbAddress.toStdString())
        return tr("The camera was disconnected.");

    QFile usb(QStringLiteral("/dev/bus/usb/") + m_usbAddress);
    constexpr auto openFlags = QIODevice::ReadWrite | QIODevice::ExistingOnly | QIODevice::Unbuffered;
    if (!usb.open(openFlags)) {
        // VirtualBox can expose the same usbfs node to a user with USB access.
        usb.setFileName(QStringLiteral("/dev/vboxusb/") + m_usbAddress);
        if (!usb.open(openFlags))
            return tr("High-speed capture needs USB write access. Install the camera’s udev rule.");
    }

    // usbfs exposes the cached device descriptor at offset zero.
    const QByteArray descriptor = usb.read(18);
    if (descriptor.size() != 18 || descriptor[1] != 0x01 ||
        qFromLittleEndian<quint16>(descriptor.constData() + 8) != 0x3564 ||
        qFromLittleEndian<quint16>(descriptor.constData() + 10) != 0xff09)
        return tr("The USB device is no longer the Meet SE 2.");

    const int fd = usb.handle();
    if (isInterruptionRequested())
        return {};
    StreamingInterface stream(fd);
    if (!stream.claim())
        return tr("Could not claim the USB streaming interface: %1").arg(usbError());

    // The standard format table omits 100 fps. GET_MIN on the streaming
    // probe returns the shortest interval for MJPEG format 1, frame 1.
    StreamControl candidate{};
    QElapsedTimer probeTimer;
    probeTimer.start();
    while (!streamControl(fd, kGetMin, kProbe, candidate) || !is100Fps(candidate)) {
        if (isInterruptionRequested())
            return {};
        if (probeTimer.hasExpired(2500))
            return tr("The camera did not report the 1080p 100 fps USB mode.");
        // A recent HDR or stream change can leave the probe temporarily unavailable.
        msleep(100);
    }
    candidate[0] |= 1; // Host is requesting a fixed frame interval.
    candidate[3] = m_mode.frameIndex;
    const quint32 interval = 10000000u / m_mode.fps;
    qToLittleEndian(interval, candidate.data() + 4);
    StreamControl negotiated{};
    if (!streamControl(fd, kSetCur, kProbe, candidate) ||
        !streamControl(fd, kGetCur, kProbe, negotiated) || negotiated[2] != 1 ||
        negotiated[3] != m_mode.frameIndex || qFromLittleEndian<quint32>(negotiated.data() + 4) != interval)
        return tr("The camera could not negotiate %1.").arg(m_mode.id());
    if (isInterruptionRequested())
        return {};
    const auto payloadSize = qFromLittleEndian<quint32>(negotiated.data() + 22);
    if (payloadSize < 2 || payloadSize > 1024 * 1024 ||
        !streamControl(fd, kSetCur, kCommit, negotiated))
        return tr("The camera could not start the high-speed USB stream.");

    QByteArray payload(payloadSize, Qt::Uninitialized);
    QByteArray frame;
    frame.reserve(kMaxFrameBytes);
    int frameId = -1;
    bool discardFrame = false;
    usbdevfs_bulktransfer transfer{kStreamEndpoint, payloadSize, 250, payload.data()};
    QElapsedTimer frameTimer;
    frameTimer.start();

    while (!isInterruptionRequested()) {
        if (frameTimer.hasExpired(kFrameTimeoutMs))
            return tr("The camera stopped delivering high-speed video.");
        const int size = ioctl(fd, USBDEVFS_BULK, &transfer);
        if (size < 0) {
            if (errno == ETIMEDOUT || errno == EINTR) {
                discardFrame = true;
                continue;
            }
            return tr("USB capture failed: %1").arg(usbError());
        }
        if (size < 2)
            continue;

        const auto headerSize = static_cast<unsigned char>(payload[0]);
        const auto flags = static_cast<unsigned char>(payload[1]);
        if ((flags & 1) != frameId) {
            frameId = flags & 1;
            frame.clear();
            discardFrame = false;
        }
        if (headerSize < 2 || headerSize > size || (flags & 0x40) ||
            frame.size() + size - headerSize > kMaxFrameBytes)
            discardFrame = true;
        if (!discardFrame)
            frame.append(payload.constData() + headerSize, size - headerSize);
        if ((flags & 2) == 0)
            continue;

        if (!discardFrame && !frame.isEmpty()) {
            QImage image = QImage::fromData(frame, "JPEG");
            if (image.size() == m_mode.size) {
                frameTimer.restart();
                if (m_frameHandler) {
                    m_frameHandler(image);
                } else {
                    const QMutexLocker lock(&m_frameMutex);
                    m_latestFrame = std::move(image);
                }
            }
        }
        discardFrame = true;
    }
    return {};
}
