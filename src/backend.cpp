#include "backend.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QStandardPaths>

namespace {
const QString kNotificationsService = QStringLiteral("org.freedesktop.Notifications");
const QString kNotificationsPath = QStringLiteral("/org/freedesktop/Notifications");
const QString kNotificationsInterface = QStringLiteral("org.freedesktop.Notifications");
} // namespace

// The settings live under ~/.config/relay unless a test hands over its own.
Backend::Backend(const QString &settingsFile, QObject *parent)
    : QObject(parent),
      m_settings(settingsFile.isEmpty()
                     ? QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/relay/relay.conf"
                     : settingsFile,
                 QSettings::IniFormat) {
    // The daemon tells every client about every notification, so filter in the
    // slots rather than relying on the service name.
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(kNotificationsService, kNotificationsPath, kNotificationsInterface, "ActionInvoked", this,
                SLOT(notificationActionInvoked(uint, QString)));
    bus.connect(kNotificationsService, kNotificationsPath, kNotificationsInterface, "NotificationClosed", this,
                SLOT(notificationWasClosed(uint, uint)));
}

bool Backend::hintDismissed() const {
    return m_settings.value("hintDismissed", false).toBool();
}

void Backend::dismissHint() {
    if (hintDismissed())
        return;
    m_settings.setValue("hintDismissed", true);
    m_settings.sync();
    emit hintDismissedChanged();
}

void Backend::setWebEnabled(bool enabled) {
    if (m_webEnabled == enabled)
        return;
    m_webEnabled = enabled;
    emit webEnabledChanged();
}

bool Backend::isWhatsAppUrl(const QUrl &url) const {
    if (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http"))
        return false;
    const QString host = url.host();
    return host == "whatsapp.com" || host.endsWith(".whatsapp.com")
        || host == "whatsapp.net" || host.endsWith(".whatsapp.net");
}

void Backend::openExternal(const QString &url) {
    const QUrl target(url);
    if (isWhatsAppUrl(target))
        return;
    if (target.scheme() != "https" && target.scheme() != "http" && target.scheme() != "mailto")
        return;
    QDesktopServices::openUrl(target);
}

QString Backend::downloadsFolder() const {
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

QString Backend::profileFolder() const {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/relay";
}

void Backend::notify(const QString &title, const QString &message, const QString &tag,
                     const QString &iconPath) {
    QDBusInterface notifications(kNotificationsService, kNotificationsPath, kNotificationsInterface,
                                 QDBusConnection::sessionBus(), this);
    if (!notifications.isValid())
        return;

    // A tag names the conversation, so a second message replaces the first
    // notification instead of stacking another one beside it.
    const uint replaces = m_idsByTag.value(tag, 0);
    const QVariantMap hints{
        {"desktop-entry", QStringLiteral("relay")},
        {"category", QStringLiteral("im.received")},
        {"image-path", iconPath.isEmpty() ? QStringLiteral("relay") : iconPath},
    };
    QDBusPendingCall call = notifications.asyncCall("Notify", QStringLiteral("Relay"), replaces,
                                                    QStringLiteral("relay"), title, message,
                                                    QStringList{QStringLiteral("default"), tr("Open")},
                                                    hints, 6000);
    auto *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, tag](QDBusPendingCallWatcher *done) {
        done->deleteLater();
        const QDBusPendingReply<uint> reply = *done;
        if (reply.isError() || tag.isEmpty())
            return;
        const uint id = reply.value();
        m_idsByTag.insert(tag, id);
        m_tagsById.insert(id, tag);
    });
}

void Backend::notificationActionInvoked(uint id, const QString &action) {
    Q_UNUSED(action)
    const QString tag = m_tagsById.take(id);
    if (tag.isEmpty())
        return;
    m_idsByTag.remove(tag);
    emit notificationClicked(tag);
}

void Backend::notificationWasClosed(uint id, uint reason) {
    Q_UNUSED(reason)
    const QString tag = m_tagsById.take(id);
    if (tag.isEmpty())
        return;
    m_idsByTag.remove(tag);
    emit notificationClosed(tag);
}
