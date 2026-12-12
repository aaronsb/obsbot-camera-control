#include "GlobalShortcuts.h"

#include <QtDBus>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
constexpr auto service = "org.freedesktop.portal.Desktop";
constexpr auto path = "/org/freedesktop/portal/desktop";
constexpr auto portal = "org.freedesktop.portal.GlobalShortcuts";
constexpr auto requestInterface = "org.freedesktop.portal.Request";
constexpr auto sessionInterface = "org.freedesktop.portal.Session";
using Shortcuts = QList<QPair<QString, QVariantMap>>;

QString token()
{
    return "obsbot_" + QUuid::createUuid().toString(QUuid::Id128);
}

QDBusMessage call(const QString &method)
{
    return QDBusMessage::createMethodCall(service, path, portal, method);
}
}

GlobalShortcuts::GlobalShortcuts(QWidget *parent)
    : QGroupBox(tr("Global Shortcuts"), parent)
    , m_bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, token()))
{
    setCheckable(true);
    setChecked(false);
    auto *layout = new QVBoxLayout(this);
    m_status = new QLabel(tr("Toggle AI tracking and recall position presets 1–3."), this);
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    layout->addWidget(m_status);
    m_configure = new QPushButton(tr("Configure Shortcuts…"), this);
    m_configure->hide();
    layout->addWidget(m_configure);

    qDBusRegisterMetaType<Shortcuts::value_type>();
    qDBusRegisterMetaType<Shortcuts>();
    // The host registry requires registration before any portal call on
    // this connection. Qt may already have used its shared connection.
    // Older portals and sandboxed apps can rely on automatic identification.
    m_bus.asyncCall(QDBusMessage::createMethodCall(service, path,
        "org.freedesktop.host.portal.Registry", "Register")
        << QStringLiteral("obsbot-control") << QVariantMap());

    m_bus.connect(service, path, portal, "Activated", this, SLOT(activated(QDBusMessage)));
    m_bus.connect(service, path, portal, "ShortcutsChanged", this, SLOT(shortcutsChanged(QDBusMessage)));
    m_bus.connect(service, {}, sessionInterface, "Closed", this, SLOT(sessionClosed(QDBusMessage)));
    m_bus.connect(service, {}, requestInterface, "Response", this,
                SLOT(response(uint,QVariantMap,QDBusMessage)));
    connect(this, &QGroupBox::toggled, this, [this](bool enabled) {
        if (enabled) {
            m_status->setText(tr("Waiting for desktop approval…"));
            request("CreateSession", {}, {{"session_handle_token", token()}});
        } else {
            stop();
            m_status->setText(tr("Toggle AI tracking and recall position presets 1–3."));
        }
    });
    connect(m_configure, &QPushButton::clicked, this, [this]() {
        m_bus.send(call("ConfigureShortcuts")
            << QDBusObjectPath(m_session) << QString() << QVariantMap());
    });
}

GlobalShortcuts::~GlobalShortcuts()
{
    stop();
    QDBusConnection::disconnectFromBus(m_bus.name());
}

void GlobalShortcuts::stop()
{
    if (!m_request.isEmpty())
        m_bus.send(QDBusMessage::createMethodCall(service, m_request, requestInterface, "Close"));
    if (!m_session.isEmpty())
        m_bus.send(QDBusMessage::createMethodCall(service, m_session, sessionInterface, "Close"));
    m_request.clear();
    m_session.clear();
    m_configure->hide();
}

void GlobalShortcuts::fail(const QString &reason)
{
    setChecked(false);
    m_status->setText(reason);
}

void GlobalShortcuts::request(const QString &method, QVariantList arguments, QVariantMap options)
{
    const QString handle = token();
    options.insert("handle_token", handle);
    // A fast portal can signal Response before the method reply arrives.
    m_request = QString(path) + "/request/" + m_bus.baseService().mid(1).replace('.', '_') + "/" + handle;
    auto message = call(method);
    arguments.append(options);
    message.setArguments(arguments);
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, expected = m_request]() {
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        watcher->deleteLater();
        if (m_request != expected) return;
        if (reply.isError()) {
            fail(tr("Could not set up global shortcuts. %1").arg(reply.error().message()));
            return;
        }
        m_request = reply.value().path();
    });
}

void GlobalShortcuts::response(uint code, const QVariantMap &results, const QDBusMessage &message)
{
    if (message.path() != m_request) return;
    m_request.clear();
    if (code != 0) {
        fail(tr("Shortcut setup was cancelled or denied."));
        return;
    }
    if (!m_session.isEmpty()) {
        showBindings(results.value("shortcuts"));
        QDBusInterface api(service, path, portal, m_bus);
        m_configure->setVisible(api.property("version").toUInt() >= 2);
        return;
    }
    m_session = results.value("session_handle").toString();
    if (m_session.isEmpty()) {
        fail(tr("The desktop did not create a shortcut session."));
        return;
    }
    Shortcuts bindings;
    for (int i = 1; i <= 3; ++i) {
        bindings.append({"preset" + QString::number(i),
            {{"description", tr("Recall position preset %1").arg(i)},
             {"preferred_trigger", QString("CTRL+ALT+%1").arg(i)}}});
    }
    bindings.append({"tracking", {{"description", tr("Toggle AI tracking")},
                                  {"preferred_trigger", "CTRL+ALT+g"}}});
    request("BindShortcuts", {QVariant::fromValue(QDBusObjectPath(m_session)),
                              QVariant::fromValue(bindings), QString()});
}

void GlobalShortcuts::showBindings(const QVariant &shortcuts)
{
    QStringList lines;
    for (const auto &binding : qdbus_cast<Shortcuts>(shortcuts)) {
        const auto trigger = binding.second.value("trigger_description").toString();
        lines << binding.second.value("description").toString() + "  "
            + (trigger.isEmpty() ? tr("Unassigned") : trigger);
    }
    m_status->setText(lines.isEmpty() ? tr("No shortcuts assigned.") : lines.join('\n'));
}

void GlobalShortcuts::activated(const QDBusMessage &message)
{
    const auto args = message.arguments();
    if (m_session.isEmpty() || args.value(0).value<QDBusObjectPath>().path() != m_session) return;
    const auto id = args.value(1).toString();
    if (id == "tracking") emit toggleTracking();
    for (int i = 1; i <= 3; ++i)
        if (id == "preset" + QString::number(i)) emit recallPreset(i - 1);
}

void GlobalShortcuts::shortcutsChanged(const QDBusMessage &message)
{
    const auto args = message.arguments();
    if (!m_session.isEmpty() && args.value(0).value<QDBusObjectPath>().path() == m_session)
        showBindings(args.value(1));
}

void GlobalShortcuts::sessionClosed(const QDBusMessage &message)
{
    if (message.path() != m_session) return;
    m_session.clear();
    fail(tr("The desktop closed the shortcut session."));
}
