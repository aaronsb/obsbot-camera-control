#pragma once

#include <QDBusConnection>
#include <QGroupBox>
#include <QVariantMap>

class QDBusMessage;
class QLabel;
class QPushButton;

// Use the desktop portal so shortcuts also work on Wayland and in the tray.
class GlobalShortcuts : public QGroupBox
{
    Q_OBJECT
public:
    explicit GlobalShortcuts(QWidget *parent = nullptr);
    ~GlobalShortcuts() override;

signals:
    void toggleTracking();
    void recallPreset(int index);

private slots:
    void response(uint code, const QVariantMap &results, const QDBusMessage &message);
    void activated(const QDBusMessage &message);
    void shortcutsChanged(const QDBusMessage &message);
    void sessionClosed(const QDBusMessage &message);

private:
    void request(const QString &method, QVariantList arguments, QVariantMap options = {});
    void stop();
    void fail(const QString &reason);
    void showBindings(const QVariant &shortcuts);

    QDBusConnection m_bus;
    QString m_session;
    QString m_request;
    QLabel *m_status;
    QPushButton *m_configure;
};
