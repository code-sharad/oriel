#include "singleinstance.h"

#include "backend.h"

#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QTimer>

#include <memory>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {
constexpr qsizetype kMaxRequestBytes = 16 * 1024;
constexpr int kReadTimeoutMs = 1000;

QString defaultServerName() {
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty() || !QFileInfo(runtime).isDir())
        runtime = QDir::tempPath();
    QString name = QDir(runtime).filePath(QStringLiteral("oriel"));
#ifdef Q_OS_UNIX
    if (runtime == QDir::tempPath())
        name += QLatin1Char('-') + QString::number(static_cast<qulonglong>(::getuid()));
#endif
    return name;
}

struct ConnectionState {
    QByteArray buffer;
    bool done = false;
};
} // namespace

SingleInstance::SingleInstance(const QString &name, QObject *parent)
    : QObject(parent), m_name(name.isEmpty() ? defaultServerName() : name) {
    // Only this user needs to talk to their own Oriel.
    m_server.setSocketOptions(QLocalServer::UserAccessOption);

    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            auto state = std::make_shared<ConnectionState>();
            auto *timer = new QTimer(socket);
            timer->setSingleShot(true);

            const auto dispatch = [this](const QByteArray &line) {
                if (line.size() > kMaxRequestBytes)
                    return;
                const QString request = QString::fromUtf8(line).trimmed();
                const QString command = request.section(' ', 0, 0);
                // The rest of the line is one argument; a link may hold spaces.
                const QString argument = request.section(' ', 1).trimmed();
                if (command == QLatin1String("show")) {
                    emit showRequested();
                } else if (command == QLatin1String("hide")) {
                    emit hideRequested();
                } else if (command == QLatin1String("toggle")) {
                    emit toggleRequested();
                } else if (command == QLatin1String("compose")) {
                    emit composeRequested();
                } else if (command == QLatin1String("open") && !argument.isEmpty()) {
                    // Never navigate the WhatsApp view to a URL the sender
                    // made up: only a normalized WhatsApp link is accepted.
                    const QUrl url = Backend::webWhatsAppUrl(argument);
                    if (url.isValid())
                        emit openRequested(url);
                }
            };

            const auto closeSocket = [socket, state, timer] {
                if (state->done)
                    return;
                state->done = true;
                timer->stop();
                socket->disconnectFromServer();
                socket->deleteLater();
            };

            const auto finishWith = [state, dispatch, closeSocket](const QByteArray &data) {
                if (state->done)
                    return;
                const qsizetype newline = data.indexOf('\n');
                const QByteArray line = newline >= 0 ? data.left(newline) : data;
                if (line.size() <= kMaxRequestBytes)
                    dispatch(line);
                closeSocket();
            };

            const auto readAvailable = [socket, state, dispatch, closeSocket] {
                if (state->done)
                    return;
                state->buffer.append(socket->readAll());
                if (state->buffer.size() > kMaxRequestBytes) {
                    closeSocket();
                    return;
                }
                const qsizetype newline = state->buffer.indexOf('\n');
                if (newline < 0)
                    return;
                const QByteArray line = state->buffer.left(newline);
                dispatch(line);
                closeSocket();
            };

            connect(socket, &QLocalSocket::readyRead, this, readAvailable);
            connect(socket, &QLocalSocket::disconnected, this, [state, finishWith] {
                finishWith(state->buffer);
            });
            connect(timer, &QTimer::timeout, this, [state, finishWith] {
                finishWith(state->buffer);
            });
            timer->start(kReadTimeoutMs);
            // Data can already be buffered before readyRead is connected.
            if (socket->bytesAvailable() > 0)
                readAvailable();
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
    // otherwise keep every launch from owning the window. A timeout against a
    // live but busy owner is different: do not steal its socket and open a
    // second window behind its back.
    if (probe.error() != QLocalSocket::ConnectionRefusedError
        && probe.error() != QLocalSocket::ServerNotFoundError) {
        qWarning("Oriel could not reach its running instance; leaving it alone.");
        return false;
    }

    QLocalServer::removeServer(m_name);
    if (!m_server.listen(m_name))
        qWarning("Oriel could not claim its local socket; a second launch may open another window.");
    return true;
}
