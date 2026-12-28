#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>
#include <QUrl>

// Keeps one Oriel per user. The first process owns a local socket; a second
// launch asks the running one for its window and exits before it starts
// another Chromium on the same WhatsApp profile.
class SingleInstance : public QObject {
    Q_OBJECT

public:
    // An empty name picks a per-user socket in the runtime directory.
    explicit SingleInstance(const QString &name = {}, QObject *parent = nullptr);

    // True when this process owns the window. Otherwise `request` is sent to
    // the running instance, and this process should exit. An empty request
    // (a background start) leaves that instance alone.
    bool acquire(const QString &request = QStringLiteral("show"));

signals:
    void showRequested();
    void hideRequested();
    void toggleRequested();
    void composeRequested();
    void openRequested(const QUrl &url);

private:
    QString m_name;
    QLocalServer m_server;
};
