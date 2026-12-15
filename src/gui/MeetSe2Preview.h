#ifndef MEETSE2PREVIEW_H
#define MEETSE2PREVIEW_H

#include <array>
#include <functional>
#include <QImage>
#include <QMutex>
#include <QThread>

class MeetSe2Preview : public QThread
{
public:
    struct Mode {
        QSize size;
        int fps;
        quint8 frameIndex;

        QString id() const;
    };
    static const std::array<Mode, 3> modes;
    static const Mode *findMode(const QString &id);
    MeetSe2Preview(QString videoDevicePath, QString usbAddress, Mode mode,
                   std::function<void(const QImage &)> frameHandler = {});

    QImage takeFrame();
    // Read only after the thread has finished.
    QString errorString() const { return m_error; }

protected:
    void run() override;

private:
    QString capture();

    QString m_videoDevicePath;
    QString m_usbAddress;
    Mode m_mode;
    std::function<void(const QImage &)> m_frameHandler;
    QMutex m_frameMutex;
    QImage m_latestFrame;
    QString m_error;
};

#endif
