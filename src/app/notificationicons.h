#pragma once

#include <QObject>
#include <QString>

// Turns a web notification's icon into a file the desktop notification daemon
// can show. Qt's QML WebEngineNotification type has no icon property, so this
// bridge stays in the app rather than relay_core: the tests never need
// WebEngine, and neither does anything that turns a notification into D-Bus.
class NotificationIcons : public QObject {
    Q_OBJECT

public:
    explicit NotificationIcons(QObject *parent = nullptr);

    // The path to a cached PNG holding the notification's icon, or an empty
    // string when it has none. The name is a hash of the image itself, so
    // conversations that share a picture share one file and a newer message
    // can never overwrite the image a toast is still reading.
    Q_INVOKABLE QString save(QObject *notification);

private:
    QString m_folder;
};
