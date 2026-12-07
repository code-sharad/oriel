#include "singleinstance.h"

#include <QLocalSocket>

SingleInstance::SingleInstance(const QString &name, QObject *parent) : QObject(parent), m_name(name) {
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
            socket->waitForReadyRead(100);
            if (socket->readAll().trimmed() == "show")
                emit showRequested();
        }
    });
}

bool SingleInstance::acquire(bool showExisting) {
    QLocalSocket probe;
    probe.connectToServer(m_name);
    if (probe.waitForConnected(300)) {
        if (showExisting) {
            probe.write("show\n");
            probe.flush();
            probe.waitForBytesWritten(300);
        }
        return false;
    }

    // A socket left behind by a session that ended without cleaning up would
    // otherwise keep every launch from owning the window.
    QLocalServer::removeServer(m_name);
    if (!m_server.listen(m_name))
        qWarning("Relay could not claim its local socket; a second launch may open another window.");
    return true;
}
