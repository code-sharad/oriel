#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>

// Keeps one Relay per user. The first process owns a local socket; a second
// launch asks the running one for its window and exits before it starts
// another Chromium on the same WhatsApp profile.
class SingleInstance : public QObject {
    Q_OBJECT

public:
    explicit SingleInstance(const QString &name = QStringLiteral("relay"), QObject *parent = nullptr);

    // True when this process is the one the window belongs to. False means the
    // request was sent to an already running Relay and this process should exit.
    bool acquire();

signals:
    void showRequested();

private:
    QString m_name;
    QLocalServer m_server;
};
