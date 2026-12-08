#include "singleinstance.h"

#include <QLocalSocket>

SingleInstance::SingleInstance(const QString &name, QObject *parent) : QObject(parent), m_name(name) {
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QLocalSocket::deleteLater);
            socket->waitForReadyRead(100);
            const QString request = QString::fromUtf8(socket->readAll()).trimmed();
            const QString command = request.section(' ', 0, 0);
            // The rest of the line is one argument; a link may hold spaces.
            const QString argument = request.section(' ', 1).trimmed();
            if (command == QLatin1String("show"))
                emit showRequested();
            else if (command == QLatin1String("hide"))
                emit hideRequested();
            else if (command == QLatin1String("toggle"))
                emit toggleRequested();
            else if (command == QLatin1String("compose"))
                emit composeRequested();
            else if (command == QLatin1String("open") && !argument.isEmpty())
                emit openRequested(QUrl(argument));
        }
    });
}

bool SingleInstance::acquire(const QString &request) {
    QLocalSocket probe;
    probe.connectToServer(m_name);
    if (probe.waitForConnected(300)) {
        if (!request.isEmpty()) {
            probe.write(request.toUtf8() + '\n');
            probe.flush();
            probe.waitForBytesWritten(300);
        }
        return false;
    }

    // A socket left behind by a session that ended without cleaning up would
    // otherwise keep every launch from owning the window.
    QLocalServer::removeServer(m_name);
    if (!m_server.listen(m_name))
        qWarning("Oriel could not claim its local socket; a second launch may open another window.");
    return true;
}
