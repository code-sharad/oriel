#include "backend.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrlQuery>

#include <cmath>

namespace {
const QString kNotificationsService = QStringLiteral("org.freedesktop.Notifications");
const QString kNotificationsPath = QStringLiteral("/org/freedesktop/Notifications");
const QString kNotificationsInterface = QStringLiteral("org.freedesktop.Notifications");

// The action the daemon runs for a plain click, on every notification.
const QString kDefaultAction = QStringLiteral("default");
// How long a toast stays up, in milliseconds.
const int kExpiry = 6000;

// The range the zoom shortcuts already enforce.
constexpr qreal kMinZoom = 0.5;
constexpr qreal kMaxZoom = 3.0;

// WhatsApp's own origins, shared by the QML-facing check and link parsing.
bool isWhatsAppHost(const QUrl &url) {
    if (!url.isValid() || (url.scheme() != "https" && url.scheme() != "http"))
        return false;
    QString host = url.host().toLower();
    while (host.endsWith('.'))
        host.chop(1);
    return host == "whatsapp.com" || host.endsWith(".whatsapp.com")
        || host == "whatsapp.net" || host.endsWith(".whatsapp.net");
}

// The first path segment is the number or invite code; extra segments (a
// trailing slash, a share suffix, a tracking path) are not part of it. The
// encoded form is used so an encoded slash cannot smuggle in more.
QString firstPathSegment(const QUrl &url) {
    const QStringList segments = url.path(QUrl::FullyEncoded).split('/', Qt::SkipEmptyParts);
    return segments.isEmpty() ? QString() : segments.first();
}
} // namespace

// The settings live under ~/.config/oriel unless a test hands over its own.
Backend::Backend(const QString &settingsFile, QObject *parent, const QString &dismissCommand)
    : QObject(parent),
      m_settings(settingsFile.isEmpty() ? settingsPath() : settingsFile, QSettings::IniFormat) {
    // The daemon tells every client about every notification, so filter in the
    // slots rather than relying on the service name.
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(kNotificationsService, kNotificationsPath, kNotificationsInterface, "ActionInvoked", this,
                SLOT(handleActionInvoked(uint, QString)));
    bus.connect(kNotificationsService, kNotificationsPath, kNotificationsInterface, "NotificationClosed", this,
                SLOT(handleNotificationClosed(uint, uint)));

    // One hour of quiet, then it lifts itself. An app suspended past the hour
    // still reports muted() false from the clock; the timer only refreshes
    // the tray.
    m_muteTimeout.setSingleShot(true);
    m_muteTimeout.setInterval(60 * 60 * 1000);
    connect(&m_muteTimeout, &QTimer::timeout, this, [this] {
        m_mutedUntil = {};
        emit mutedChanged();
    });

    // Omarchy's shell is the notification daemon here, and it keeps a card on
    // screen after CloseNotification; its own command dismisses by summary.
    // Elsewhere the freedesktop call is the one that works, and this stays
    // empty.
    if (!dismissCommand.isEmpty()) {
        m_dismissCommand = dismissCommand;
    } else {
        m_dismissCommand = QStandardPaths::findExecutable(QStringLiteral("omarchy-notification-dismiss"));
        if (m_dismissCommand.isEmpty()) {
            const QString installed = QStringLiteral("/usr/share/omarchy/bin/omarchy-notification-dismiss");
            if (QFileInfo(installed).isExecutable())
                m_dismissCommand = installed;
        }
    }

    bool zoomOk = false;
    qreal savedZoom = m_settings.value("zoom").toReal(&zoomOk);
    if (!zoomOk || !std::isfinite(savedZoom))
        savedZoom = 1.0;
    m_zoom = qBound(kMinZoom, savedZoom, kMaxZoom);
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
    return isWhatsAppHost(url);
}

void Backend::openExternal(const QString &url) {
    const QUrl target(url);
    if (isWhatsAppUrl(target))
        return;
    if (target.scheme() != "https" && target.scheme() != "http" && target.scheme() != "mailto")
        return;
    QDesktopServices::openUrl(target);
}

QUrl Backend::webWhatsAppUrl(const QString &argument) {
    const QString text = argument.trimmed();
    if (text.isEmpty())
        return {};
    const QUrl url(text);
    if (!url.isValid())
        return {};

    const QString scheme = url.scheme().toLower();
    const QString host = url.host().toLower();

    // whatsapp://send?phone=… and whatsapp://chat?code=… are the two scheme
    // forms with a web equivalent.
    if (scheme == QLatin1String("whatsapp")) {
        if (host == QLatin1String("send")) {
            QUrl web(QStringLiteral("https://web.whatsapp.com/send"));
            web.setQuery(QUrlQuery(url));
            return web;
        }
        if (host == QLatin1String("chat")) {
            const QString code = QUrlQuery(url).queryItemValue(QStringLiteral("code"));
            if (code.isEmpty())
                return {};
            QUrl web(QStringLiteral("https://web.whatsapp.com/accept"));
            QUrlQuery query;
            query.addQueryItem(QStringLiteral("code"), code);
            web.setQuery(query);
            return web;
        }
        return {};
    }
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http"))
        return {};

    // wa.me/<number>[?text=…] takes the number from the path and moves it
    // into the query web.whatsapp.com expects.
    if (host == QLatin1String("wa.me")) {
        const QString number = firstPathSegment(url);
        static const QRegularExpression digits(QStringLiteral("^[0-9+]{1,20}$"));
        if (!digits.match(number).hasMatch())
            return {};
        QUrlQuery query(url);
        query.removeAllQueryItems(QStringLiteral("phone"));
        query.addQueryItem(QStringLiteral("phone"), number);
        QUrl web(QStringLiteral("https://web.whatsapp.com/send"));
        web.setQuery(query);
        return web;
    }
    if (host == QLatin1String("api.whatsapp.com")
        && (url.path() == QLatin1String("/send") || url.path() == QLatin1String("/send/"))) {
        QUrl web(QStringLiteral("https://web.whatsapp.com/send"));
        web.setQuery(QUrlQuery(url));
        return web;
    }
    // A group or community invite page is a code; WhatsApp Web accepts it
    // directly, without the intermediate site the browser would show.
    if (host == QLatin1String("chat.whatsapp.com")) {
        const QString code = firstPathSegment(url);
        static const QRegularExpression inviteCode(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
        if (!inviteCode.match(code).hasMatch())
            return {};
        QUrl web(QStringLiteral("https://web.whatsapp.com/accept"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("code"), code);
        web.setQuery(query);
        return web;
    }
    return isWhatsAppHost(url) ? url : QUrl();
}

QString Backend::downloadsFolder() const {
    return QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
}

bool Backend::prepareDownloadsFolder() const {
    const QString folder = downloadsFolder();
    return !folder.isEmpty() && QDir().mkpath(folder);
}

QString Backend::profilePath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/oriel";
}

QString Backend::settingsPath() {
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/oriel/oriel.conf";
}

QString Backend::profileFolder() const {
    return profilePath();
}

bool Backend::notifyMessage(const QString &title, const QString &message, const QString &tag,
                            const QString &iconPath) {
    // A tagged notification is muted by its conversation tag; an untagged one
    // is muted by its conversation title, which works across messages.
    if (muted() || m_mutedTags.contains(tag)
        || m_mutedTags.contains(QStringLiteral("title:") + title)) {
        // A toast still in flight from before the mute must not land after it.
        if (!tag.isEmpty())
            m_tagSeq.insert(tag, ++m_sendSeq);
        return false;
    }
    // "default" is the card click; the daemon runs it when the toast is
    // clicked. The other two become buttons on the toast.
    const QStringList actions{
        kDefaultAction, tr("Open"),
        QStringLiteral("read"), tr("Mark read"),
        QStringLiteral("mute"), tr("Mute chat"),
    };
    const QVariantMap hints{
        {"desktop-entry", QStringLiteral("oriel")},
        {"category", QStringLiteral("im.received")},
        {"image-path", iconPath.isEmpty() ? QStringLiteral("oriel") : iconPath},
    };
    send(title, message, actions, hints, m_idsByTag.value(tag, 0), tag, {});
    return true;
}

void Backend::notifyDownload(const QString &title, const QString &fileName, const QString &filePath) {
    const QStringList actions{
        kDefaultAction, tr("Open"),
        QStringLiteral("folder"), tr("Show in folder"),
    };
    const QVariantMap hints{
        {"desktop-entry", QStringLiteral("oriel")},
        {"category", QStringLiteral("transfer.complete")},
        {"image-path", QStringLiteral("oriel")},
    };
    send(title, fileName, actions, hints, 0, {}, filePath);
}

void Backend::notifyLinkNeeded() {
    const QVariantMap hints{
        {"desktop-entry", QStringLiteral("oriel")},
        {"category", QStringLiteral("device")},
        {"image-path", QStringLiteral("oriel")},
    };
    send(tr("Link your phone"),
         tr("Scan the QR code in Oriel to use WhatsApp again."),
         {kDefaultAction, tr("Open Oriel")}, hints, m_statusId, {}, {}, true);
}

void Backend::notifyOffline() {
    const QVariantMap hints{
        {"desktop-entry", QStringLiteral("oriel")},
        {"category", QStringLiteral("device")},
        {"image-path", QStringLiteral("oriel")},
    };
    send(tr("Can't reach WhatsApp"),
         tr("Check your connection. Oriel keeps retrying."),
         {kDefaultAction, tr("Open Oriel")}, hints, m_statusId, {}, {}, true);
}

bool Backend::titleIsLinked(const QString &title) const {
    static const QRegularExpression linked(
        QStringLiteral("^\\s*(?:\\(\\d+\\)\\s*)?WhatsApp\\s*$"));
    return linked.match(title).hasMatch();
}

bool Backend::titleIsLogin(const QString &title) const {
    static const QRegularExpression login(QStringLiteral("^\\s*WhatsApp Web\\s*$"));
    return login.match(title).hasMatch();
}

void Backend::muteConversation(const QString &tag) {
    if (!tag.isEmpty())
        m_mutedTags.insert(tag);
}

void Backend::unmuteConversations() {
    m_mutedTags.clear();
}

bool Backend::hasMutedConversations() const {
    return !m_mutedTags.isEmpty();
}

bool Backend::muted() const {
    return m_mutedUntil.isValid() && m_mutedUntil > QDateTime::currentDateTime();
}

void Backend::toggleMute() {
    if (muted()) {
        m_mutedUntil = {};
        m_muteTimeout.stop();
    } else {
        m_mutedUntil = QDateTime::currentDateTime().addSecs(60 * 60);
        m_muteTimeout.start();
    }
    emit mutedChanged();
}

void Backend::requestReload() {
    emit reloadRequested();
}

void Backend::setZoom(qreal zoom) {
    if (!std::isfinite(zoom))
        return;
    const qreal clamped = qBound(kMinZoom, zoom, kMaxZoom);
    if (qFuzzyCompare(m_zoom, clamped))
        return;
    m_zoom = clamped;
    m_settings.setValue("zoom", m_zoom);
    m_settings.sync();
    emit zoomChanged();
}

void Backend::clearNotifications() {
    // Also invalidate replies that are still in flight: a toast the daemon
    // sends back after the window is already forward must not reappear.
    ++m_epoch;
    m_tagSeq.clear();
    m_statusSeq = 0;

    if (m_tagsById.isEmpty() && m_pathsById.isEmpty() && m_summariesById.isEmpty()
        && m_statusIds.isEmpty())
        return;

    // Copy first: closing a toast can make the daemon report it back, and the
    // slots clear these maps as they go.
    const QHash<uint, QString> tags = m_tagsById;
    const QHash<uint, QString> summaries = m_summariesById;
    QSet<uint> ids;
    for (auto it = tags.constBegin(); it != tags.constEnd(); ++it)
        ids.insert(it.key());
    for (auto it = m_pathsById.constBegin(); it != m_pathsById.constEnd(); ++it)
        ids.insert(it.key());
    for (auto it = summaries.constBegin(); it != summaries.constEnd(); ++it)
        ids.insert(it.key());
    for (const uint id : m_statusIds)
        ids.insert(id);
    m_tagsById.clear();
    m_idsByTag.clear();
    m_pathsById.clear();
    m_summariesById.clear();
    m_statusIds.clear();
    m_statusId = 0;

    for (const uint id : ids)
        closeNotification(id);

    // Freedesktop's CloseNotification is what other daemons honour. The
    // Omarchy shell keeps its card on screen and lets a sender take it back
    // only by summary, which is how its own notifications command does it.
    // The summary is a web page's text, so it goes in as one argv element,
    // never through a shell.
    QSet<QString> dismissed;
    for (auto it = summaries.constBegin(); it != summaries.constEnd(); ++it) {
        const QString &summary = it.value();
        if (m_dismissCommand.isEmpty() || summary.isEmpty() || dismissed.contains(summary))
            continue;
        dismissed.insert(summary);
        QProcess::startDetached(m_dismissCommand, {summary});
    }

    QSet<QString> told;
    for (const QString &tag : tags) {
        if (told.contains(tag))
            continue;
        told.insert(tag);
        emit notificationClosed(tag);
    }
}

int Backend::unreadCount(const QString &title) {
    static const QRegularExpression unread(QStringLiteral("^\\s*\\((\\d+)\\)"));
    const QRegularExpressionMatch match = unread.match(title);
    if (!match.hasMatch())
        return 0;
    bool ok = false;
    const int count = match.captured(1).toInt(&ok);
    return ok && count > 0 ? count : 0;
}

void Backend::send(const QString &title, const QString &message, const QStringList &actions,
                   const QVariantMap &hints, uint replaces, const QString &tag,
                   const QString &path, bool status) {
    const quint64 epoch = m_epoch;
    const quint64 seq = ++m_sendSeq;
    if (status)
        m_statusSeq = seq;
    if (!tag.isEmpty())
        m_tagSeq.insert(tag, seq);

    QDBusMessage call = QDBusMessage::createMethodCall(
        kNotificationsService, kNotificationsPath, kNotificationsInterface, QStringLiteral("Notify"));
    call << QStringLiteral("Oriel") << replaces << QStringLiteral("oriel")
         << title << message << actions << QVariant::fromValue(hints) << kExpiry;

    // No interface object: its isValid() introspects the daemon on every
    // notification, which is a round trip before the toast is even sent.
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, tag, path, title, status, epoch, seq](QDBusPendingCallWatcher *done) {
        done->deleteLater();
        const QDBusPendingReply<uint> reply = *done;
        if (reply.isError()) {
            if (epoch != m_epoch) {
                if (!tag.isEmpty() && !m_tagSeq.contains(tag))
                    emit notificationClosed(tag);
                return;
            }
            if (status && m_statusSeq == seq)
                m_statusSeq = 0;
            if (!tag.isEmpty() && m_tagSeq.value(tag) == seq) {
                m_tagSeq.remove(tag);
                // The replacement failed, so the old toast's actions can no
                // longer reach a page notification; close it with the new.
                if (const uint old = m_idsByTag.take(tag); old != 0) {
                    m_tagsById.remove(old);
                    m_pathsById.remove(old);
                    m_summariesById.remove(old);
                    closeNotification(old);
                }
                emit notificationClosed(tag);
            }
            return;
        }
        const uint id = reply.value();
        // A reply from before a clear, or an older notification for the same
        // conversation, has already been superseded: close that toast and do
        // not let it claim the conversation's id. Do not close an id a newer
        // reply already owns, in case a daemon reuses ids.
        if (epoch != m_epoch || (status && m_statusSeq != seq)
            || (!tag.isEmpty() && m_tagSeq.value(tag) != seq)) {
            const bool tracked = m_tagsById.contains(id) || m_pathsById.contains(id)
                                 || m_summariesById.contains(id) || m_statusIds.contains(id);
            if (!tracked)
                closeNotification(id);
            // The page notification for a send cleared before its reply is
            // still waiting for its closed signal, unless a newer send for the
            // same conversation has already taken its place.
            if (epoch != m_epoch && !tag.isEmpty() && !m_tagSeq.contains(tag))
                emit notificationClosed(tag);
            return;
        }
        if (status) {
            // Only one status toast is wanted at a time; a newer one replaces
            // the old, whose id must stop opening Oriel.
            if (m_statusId != 0 && m_statusId != id) {
                m_statusIds.remove(m_statusId);
                m_summariesById.remove(m_statusId);
            }
            m_statusId = id;
            m_statusIds.insert(id);
        }
        if (!tag.isEmpty()) {
            // A replacement may come back with a new id; the old one must not
            // keep routing actions or summaries from this conversation.
            if (const uint old = m_idsByTag.value(tag, 0); old != 0 && old != id) {
                m_tagsById.remove(old);
                m_pathsById.remove(old);
                m_summariesById.remove(old);
            }
            m_idsByTag.insert(tag, id);
            m_tagsById.insert(id, tag);
        }
        m_summariesById.insert(id, title);
        if (!path.isEmpty())
            m_pathsById.insert(id, path);
    });
}

void Backend::closeNotification(uint id) {
    QDBusMessage call = QDBusMessage::createMethodCall(
        kNotificationsService, kNotificationsPath, kNotificationsInterface,
        QStringLiteral("CloseNotification"));
    call << id;
    QDBusConnection::sessionBus().asyncCall(call);
}

void Backend::handleActionInvoked(uint id, const QString &action) {
    if (m_statusIds.remove(id)) {
        if (m_statusId == id) {
            m_statusId = 0;
            m_statusSeq = 0;
        }
        m_summariesById.remove(id);
        closeNotification(id);
        // A status toast has one job: bring Oriel forward so the phone can be
        // linked or the connection can be watched.
        emit showRequested();
        return;
    }

    const QString tag = m_tagsById.take(id);
    const QString path = m_pathsById.take(id);
    m_summariesById.remove(id);
    // The id may already belong to a newer toast for the same conversation.
    if (!tag.isEmpty() && m_idsByTag.value(tag) == id)
        m_idsByTag.remove(tag);

    if (!path.isEmpty()) {
        const QFileInfo file(path);
        if (action == kDefaultAction || action == QStringLiteral("open")) {
            // A file removed since the toast went up: its folder is still the
            // closest thing the click can open.
            QDesktopServices::openUrl(QUrl::fromLocalFile(file.exists() ? path : file.absolutePath()));
        } else if (action == QStringLiteral("folder")) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath()));
        }
        closeNotification(id);
        return;
    }
    if (tag.isEmpty())
        return;
    if (action == kDefaultAction) {
        closeNotification(id);
        emit notificationClicked(tag);
        return;
    }
    // A sender action does not close the toast on every daemon, so ask.
    closeNotification(id);
    emit notificationActionInvoked(tag, action);
}

void Backend::handleNotificationClosed(uint id, uint reason) {
    Q_UNUSED(reason)
    m_summariesById.remove(id);
    if (m_statusIds.remove(id)) {
        if (m_statusId == id) {
            m_statusId = 0;
            m_statusSeq = 0;
        }
        return;
    }

    const QString tag = m_tagsById.take(id);
    m_pathsById.remove(id);
    if (tag.isEmpty())
        return;
    if (m_idsByTag.value(tag) == id)
        m_idsByTag.remove(tag);
    emit notificationClosed(tag);
}
