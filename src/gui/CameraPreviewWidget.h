#ifndef CAMERAPREVIEWWIDGET_H
#define CAMERAPREVIEWWIDGET_H

#include <QWidget>
#include <QDeadlineTimer>
#include <QTimer>
#include <QCamera>
#include <QCameraFormat>
#include <memory>
#include "FilterPreviewWidget.h"

class QCameraDevice;
class QComboBox;
class QLabel;
class MeetSe2Preview;
class QMediaCaptureSession;
class QPushButton;
class QTimer;
class QVideoSink;
class QWidget;
class VirtualCameraStreamer;

/**
 * @brief Camera preview widget with enable/disable control
 *
 * Features:
 * - Starts disabled by default
 * - Auto-disables when window is minimized or hidden
 * - Uses the Qt camera backend for standard preview formats
 * - Allows user to review effects of camera settings
 */
class CameraPreviewWidget : public QWidget
{
    Q_OBJECT

public:
    explicit CameraPreviewWidget(QWidget *parent = nullptr);
    ~CameraPreviewWidget();

    bool isPreviewEnabled() const;
    bool isHighFrameRatePreviewActive() const;
    void enablePreview(bool enabled);
    void waitForMeetSe2HdrChange();
    void setCameraDeviceId(const QString &deviceId);
    void setMeetSe2HighResolutionMode(bool enabled) { m_meetSe2HighResolutionMode = enabled; }
    QString cameraDeviceId() const { return m_requestedDeviceId; }
    QString preferredFormatId() const { return m_selectedFormatId; }
    void setPreferredFormatId(const QString &formatId);
    void setControlsVisible(bool visible);
    void setVirtualCameraStreamer(VirtualCameraStreamer *streamer);
    void setVideoEffects(const FilterPreviewWidget::VideoEffectsSettings &settings);
    void setRotationLockAvailable(bool available);
    void setFrameRotation(int degrees);
    FilterPreviewWidget::VideoEffectsSettings videoEffects() const;
    void captureSnapshot();

signals:
    void previewStateChanged(bool enabled);
    void aspectRatioChanged(double ratio);  // width / height
    void previewStarted();  // Emitted when preview successfully starts
    void previewFailed(const QString &error);  // Emitted when preview fails to start
    void preferredFormatChanged(const QString &formatId);
    void snapshotCaptured(const QImage &image);

private slots:
    void onCameraError(QCamera::Error error);
    void onFormatSelectionChanged(int index);
    void onCameraActiveChanged(bool active);

private:
    void setupUI();
    void initializeCamera(const QCameraDevice &device);
    void startPreview();
    void stopPreview();
    void pollDirectPreview();
    void handleIncomingFrame(const QVideoFrame &frame);
    QCameraFormat findFormatById(const QString &id) const;
    QCameraDevice resolveCameraDevice() const;
    void refreshFormatOptions(const QCameraDevice &device);
    void applySelectedFormat();
    void updateAspectRatioFromFormat(const QCameraFormat &format);
    void updateAspectRatio(const QSize &sourceSize);
    void updateStatus(const QString &message);
    QCameraFormat selectBestFallbackFormat() const;
    QCameraFormat chooseDefaultFormat() const;
    bool isJpegFormat(const QCameraFormat &format) const;

    QCamera *m_camera;
    QMediaCaptureSession *m_captureSession;
    QVideoSink *m_videoSink;
    FilterPreviewWidget *m_filterPreviewWidget;
    QComboBox *m_formatCombo;
    QLabel *m_statusLabel;
    QPushButton *m_rotationLockButton;
    QWidget *m_controlRow;
    VirtualCameraStreamer *m_virtualCameraStreamer;
    QString m_selectedFormatId;
    QString m_requestedDeviceId;
    QString m_directUsbAddress;
    bool m_meetSe2HighResolutionMode = false;
    int m_detectedRotation = 0;
    QList<QCameraFormat> m_availableFormats;
    std::unique_ptr<MeetSe2Preview> m_directPreview;
    QTimer *m_directPreviewTimer;
    QDeadlineTimer m_hdrSettleDeadline;
    QTimer m_deferredPreviewStart;

    bool m_previewEnabled;
    bool m_isApplyingFormat;
    bool m_directPreviewStarted = false;
    QMetaObject::Connection m_snapshotConnection;
};

#endif // CAMERAPREVIEWWIDGET_H
