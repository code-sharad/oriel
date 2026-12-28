#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

// Oriel's state outside the web page: the first-run hint, the web view switch
// the tests turn off, external links, and the bridge between a web
// notification and the desktop's notification daemon.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hintDismissed READ hintDismissed NOTIFY hintDismissedChanged)
    Q_PROPERTY(bool webEnabled READ webEnabled WRITE setWebEnabled NOTIFY webEnabledChanged)
    Q_PROPERTY(bool muted READ muted NOTIFY mutedChanged)
    Q_PROPERTY(qreal zoom READ zoom WRITE setZoom NOTIFY zoomChanged)

public:
    // Tests pass a temp settings file so they never touch the user's own, and
    // a dismiss command so they never run Omarchy's own notifier.
    explicit Backend(const QString &settingsFile = {}, QObject *parent = nullptr,
                     const QString &dismissCommand = {});

    bool hintDismissed() const;
    Q_INVOKABLE void dismissHint();

    // The window always wants the web view; only the tests switch it off, so
    // they can check the frame without loading Chromium or the network.
    bool webEnabled() const { return m_webEnabled; }
    void setWebEnabled(bool enabled);

    // WhatsApp's own origins stay in the window; every other link goes to the
    // user's browser.
    Q_INVOKABLE bool isWhatsAppUrl(const QUrl &url) const;
    Q_INVOKABLE void openExternal(const QString &url);

    // A whatsapp://, wa.me, or api.whatsapp.com link as the equivalent
    // web.whatsapp.com page, or an invalid URL when the argument is not a
    // link Oriel can open.
    static QUrl webWhatsAppUrl(const QString &argument);

    Q_INVOKABLE QString downloadsFolder() const;
    // Makes sure the folder exists before Qt accepts a download into it.
    Q_INVOKABLE bool prepareDownloadsFolder() const;
    // The Chromium profile (login, local storage, cache) lives here.
    Q_INVOKABLE QString profileFolder() const;
    // Where Oriel keeps its files. Static so startup can import Relay's data
    // before this object reads the settings.
    static QString profilePath();
    static QString settingsPath();

    // A message notification. The tag names the conversation, so a newer
    // message replaces its toast; iconPath is an image file the desktop can
    // draw, or empty for the app's own icon. A muted conversation is kept off
    // the desktop entirely; false then tells the page not to wait on a toast.
    Q_INVOKABLE bool notifyMessage(const QString &title, const QString &message,
                                   const QString &tag, const QString &iconPath);
    // A finished download: clicking its toast opens the file, and a button
    // reveals it in the file manager.
    Q_INVOKABLE void notifyDownload(const QString &title, const QString &fileName,
                                    const QString &filePath);
    // WhatsApp needs the phone again, or the connection has been failing.
    // Either toast brings Oriel forward.
    Q_INVOKABLE void notifyLinkNeeded();
    Q_INVOKABLE void notifyOffline();

    // WhatsApp's title says whether this browser is linked ("WhatsApp",
    // "(3) WhatsApp") or waiting for a phone ("WhatsApp Web").
    Q_INVOKABLE bool titleIsLinked(const QString &title) const;
    Q_INVOKABLE bool titleIsLogin(const QString &title) const;

    // Conversations muted from a notification's action button. A mute lasts
    // for the session: it is about the noise now, not a setting to manage.
    Q_INVOKABLE void muteConversation(const QString &tag);
    Q_INVOKABLE void unmuteConversations();
    Q_INVOKABLE bool hasMutedConversations() const;

    // Quiet for an hour, from the tray: every message notification is
    // skipped and lifts itself when the hour is up. Downloads still arrive.
    bool muted() const;
    Q_INVOKABLE void toggleMute();

    // The tray's Reload, so the window does not have to be in front first.
    Q_INVOKABLE void requestReload();

    // Opening Oriel means the toasts have been seen: close them on the
    // desktop and let the page know they were dismissed.
    Q_INVOKABLE void clearNotifications();

    // The page's zoom, kept between launches. It is the one view setting a
    // reader can tune to taste, so it belongs with the hint and the mute.
    qreal zoom() const { return m_zoom; }
    void setZoom(qreal zoom);

    // WhatsApp puts "(3)" in front of its title while three chats wait.
    static int unreadCount(const QString &title);

signals:
    void hintDismissedChanged();
    void webEnabledChanged();
    void mutedChanged();
    void zoomChanged();
    void reloadRequested();
    void showRequested();
    void notificationClicked(const QString &tag);
    void notificationActionInvoked(const QString &tag, const QString &action);
    void notificationClosed(const QString &tag);

private slots:
    void handleActionInvoked(uint id, const QString &action);
    void handleNotificationClosed(uint id, uint reason);

private:
    // The one place a notification is sent. `tag` routes a message action
    // back to its conversation; `path` is the file a download toast acts on.
    void send(const QString &title, const QString &message, const QStringList &actions,
              const QVariantMap &hints, uint replaces, const QString &tag, const QString &path,
              bool status = false);
    void closeNotification(uint id);

    QSettings m_settings;
    bool m_webEnabled = true;
    qreal m_zoom = 1.0;
    QSet<QString> m_mutedTags;
    QDateTime m_mutedUntil;
    QTimer m_muteTimeout;
    QString m_dismissCommand;
    QHash<uint, QString> m_tagsById;
    QHash<QString, uint> m_idsByTag;
    QHash<uint, QString> m_pathsById;
    QHash<uint, QString> m_summariesById;
    QSet<uint> m_statusIds;
    uint m_statusId = 0;
    // Replies are asynchronous and can arrive out of order. An epoch tells
    // replies begun before clearNotifications apart from current ones, and a
    // sequence per conversation keeps an older reply from claiming its tag.
    quint64 m_epoch = 0;
    quint64 m_sendSeq = 0;
    QHash<QString, quint64> m_tagSeq;
    quint64 m_statusSeq = 0;
};
