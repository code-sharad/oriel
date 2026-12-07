#pragma once

#include <QHash>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QUrl>

// Relay's state outside the web page: the first-run hint, the web view switch
// the tests turn off, external links, and the bridge from a web notification
// to the desktop's notification daemon.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hintDismissed READ hintDismissed NOTIFY hintDismissedChanged)
    Q_PROPERTY(bool webEnabled READ webEnabled WRITE setWebEnabled NOTIFY webEnabledChanged)

public:
    // Tests pass a temp settings file so they never touch the user's own.
    explicit Backend(const QString &settingsFile = {}, QObject *parent = nullptr);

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

    Q_INVOKABLE QString downloadsFolder() const;
    // The Chromium profile (login, local storage, cache) lives here.
    Q_INVOKABLE QString profileFolder() const;

    // The page notified; show it through org.freedesktop.Notifications and
    // report back when the user clicks or dismisses it, so the page learns.
    // iconPath is an image file the desktop can draw; empty means the app's
    // own icon.
    Q_INVOKABLE void notify(const QString &title, const QString &message, const QString &tag,
                            const QString &iconPath);

signals:
    void hintDismissedChanged();
    void webEnabledChanged();
    void notificationClicked(const QString &tag);
    void notificationClosed(const QString &tag);

private slots:
    void notificationActionInvoked(uint id, const QString &action);
    void notificationWasClosed(uint id, uint reason);

private:
    QSettings m_settings;
    bool m_webEnabled = true;
    QHash<uint, QString> m_tagsById;
    QHash<QString, uint> m_idsByTag;
};
