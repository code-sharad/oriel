#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusVirtualObject>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

#include <limits>
#include <optional>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include "backend.h"
#include "migration.h"
#include "setup.h"
#include "singleinstance.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

bool itemHasText(QQuickItem *from, const QString &wanted) {
    for (auto *child : from->childItems()) {
        if (child->property("text").toString() == wanted || itemHasText(child, wanted))
            return true;
    }
    return false;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    QDirIterator iterator(folder, {"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
        const QFileInfo info(iterator.next());
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if (word == "translate" && code.mid(start - 18, 18) == QLatin1String("QCoreApplication::")
                    && i < code.size() && code[i] == '(') {
                    ++i;
                    skipSpace();
                    if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                        *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                        continue;
                    }
                    QString context;
                    do {
                        literal(&context);
                        skipSpace();
                    } while (i < code.size() && code[i] == '"');
                    if (i >= code.size() || code[i] != ',') {
                        *problems << info.fileName() + ": translate without a source: "
                                         + code.mid(start, 40);
                        continue;
                    }
                    ++i;
                    skipSpace();
                    if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                        *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                        continue;
                    }
                    QString text;
                    do {
                        literal(&text);
                        skipSpace();
                    } while (i < code.size() && code[i] == '"');
                    // The arguments after the text, to the call's closing parenthesis.
                    int depth = 0, commas = 0;
                    while (i < code.size()) {
                        const QChar d = code[i];
                        if (d == '"' || d == '\'') {
                            QString skipped;
                            literal(&skipped);
                            continue;
                        }
                        if (d == '(' || d == '[' || d == '{')
                            ++depth;
                        else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                            break;
                        else if (d == ',' && depth == 0)
                            ++commas;
                        ++i;
                    }
                    found[text] = found.value(text) || commas >= 2;
                    continue;
                }
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// A fake org.freedesktop.Notifications for the backend tests. It can hold
// replies so tests can deliver them out of order or after a clear.
class FakeNotifications : public QDBusVirtualObject {
public:
    struct Call {
        uint replaces = 0;
        QString summary;
        QString body;
        QStringList actions;
        int timeout = 0;
        QDBusMessage message;
    };

    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        if (message.interface() != QLatin1String("org.freedesktop.Notifications"))
            return false;
        if (message.member() == QLatin1String("Notify")) {
            Call call;
            const QList<QVariant> args = message.arguments();
            if (args.size() >= 8) {
                call.replaces = args.at(1).toUInt();
                call.summary = args.at(3).toString();
                call.body = args.at(4).toString();
                call.actions = args.at(5).toStringList();
                call.timeout = args.at(7).toInt();
            }
            call.message = message;
            calls.append(call);
            if (failNotify)
                connection.send(message.createErrorReply(QDBusError::Failed, QStringLiteral("down")));
            else if (autoReply)
                reply(calls.size() - 1, nextId++);
            return true;
        }
        if (message.member() == QLatin1String("CloseNotification")) {
            closed.append(message.arguments().value(0).toUInt());
            connection.send(message.createReply());
            return true;
        }
        return false;
    }

    void reply(int index, uint id) {
        if (!bus || index < 0 || index >= calls.size())
            return;
        bus->send(calls.at(index).message.createReply(QVariant::fromValue(id)));
    }

    void emitAction(uint id, const QString &action = QStringLiteral("default")) {
        if (!bus)
            return;
        QDBusMessage signal = QDBusMessage::createSignal(
            QStringLiteral("/org/freedesktop/Notifications"),
            QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("ActionInvoked"));
        signal << id << action;
        bus->send(signal);
    }

    void emitClosed(uint id, uint reason = 1) {
        if (!bus)
            return;
        QDBusMessage signal = QDBusMessage::createSignal(
            QStringLiteral("/org/freedesktop/Notifications"),
            QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("NotificationClosed"));
        signal << id << reason;
        bus->send(signal);
    }

    QDBusConnection *bus = nullptr;
    QList<Call> calls;
    QList<uint> closed;
    bool autoReply = true;
    bool failNotify = false;
    uint nextId = 1;
};

struct NotificationService {
    static constexpr const char *kConnectionName = "oriel-test-notifications";
    FakeNotifications fake;
    std::optional<QDBusConnection> bus;
    bool active = false;

    NotificationService() {
        if (!QDBusConnection::sessionBus().isConnected())
            return;
        // A second connection keeps Qt from short-circuiting calls between
        // the test and the fake daemon as a local, blocking method call.
        QDBusConnection connection =
            QDBusConnection::connectToBus(QDBusConnection::SessionBus, QString::fromLatin1(kConnectionName));
        if (!connection.isConnected())
            return;
        bus.emplace(std::move(connection));
        fake.bus = &*bus;
        if (!bus->registerService(QStringLiteral("org.freedesktop.Notifications")))
            return;
        if (!bus->registerVirtualObject(QStringLiteral("/org/freedesktop/Notifications"), &fake,
                                        QDBusConnection::SingleNode)) {
            bus->unregisterService(QStringLiteral("org.freedesktop.Notifications"));
            return;
        }
        active = true;
    }

    ~NotificationService() {
        if (!bus)
            return;
        if (active) {
            bus->unregisterObject(QStringLiteral("/org/freedesktop/Notifications"));
            bus->unregisterService(QStringLiteral("org.freedesktop.Notifications"));
        }
        QDBusConnection::disconnectFromBus(QString::fromLatin1(kConnectionName));
    }
};

// A dismiss command that records the summaries it is given, so tests never
// invoke Omarchy's own notifier.
QString fakeDismiss(const QString &directory, QString *logPath) {
    const QString command = directory + "/dismiss";
    *logPath = directory + "/dismissals";
    const QByteArray script = QByteArray("#!/bin/sh\nprintf '%s\\n' \"$1\" >> '")
        + directory.toUtf8() + "/dismissals'\n";
    write(command, script);
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QStringList linesOf(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts);
}

// A PATH with the setup helpers, so `oriel --setup` can run against a temp home.
QString fakeSetupBin(const QString &directory) {
    QDir().mkpath(directory);
    for (const QString &name : {QStringLiteral("xdg-mime"), QStringLiteral("update-desktop-database")}) {
        const QString path = directory + "/" + name;
        write(path, "#!/bin/sh\nexit 0\n");
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    return directory;
}

QProcessEnvironment cleanDisplayEnv(const QString &home, const QString &config, const QString &data,
                                    const QString &path) {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove(QStringLiteral("DISPLAY"));
    env.remove(QStringLiteral("WAYLAND_DISPLAY"));
    env.remove(QStringLiteral("QT_QPA_PLATFORM"));
    env.insert(QStringLiteral("HOME"), home);
    env.insert(QStringLiteral("XDG_CONFIG_HOME"), config);
    env.insert(QStringLiteral("XDG_DATA_HOME"), data);
    if (!path.isEmpty())
        env.insert(QStringLiteral("PATH"), path);
    return env;
}

struct ProcessResult {
    bool finished = false;
    int exitCode = -1;
    QProcess::ExitStatus exitStatus = QProcess::CrashExit;
    QString out;
    QString err;
};

ProcessResult runProcess(const QString &program, const QStringList &arguments,
                         const QProcessEnvironment &env, int timeout = 10000) {
    QProcess process;
    process.setProcessEnvironment(env);
    process.start(program, arguments);
    ProcessResult result;
    result.finished = process.waitForFinished(timeout);
    if (result.finished) {
        result.exitCode = process.exitCode();
        result.exitStatus = process.exitStatus();
    }
    result.out = QString::fromUtf8(process.readAllStandardOutput());
    result.err = QString::fromUtf8(process.readAllStandardError());
    return result;
}

} // namespace

class OrielTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    // The first-run hint is the one setting the app keeps, so it must survive a
    // restart rather than showing on every launch.
    void hintIsDismissedForGood() {
        QTemporaryDir dir;
        const QString settings = dir.filePath("settings.ini");
        {
            Backend backend(settings);
            QVERIFY(!backend.hintDismissed());
            backend.dismissHint();
            QVERIFY(backend.hintDismissed());
        }
        Backend reopened(settings);
        QVERIFY(reopened.hintDismissed());
    }

    // WhatsApp's own origins stay in the window, everything else is a link for
    // the user's browser, and no other scheme is ever opened.
    void whatsAppOriginsStayInTheWindow() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QVERIFY(backend.isWhatsAppUrl(QUrl("https://web.whatsapp.com/")));
        QVERIFY(backend.isWhatsAppUrl(QUrl("https://static.whatsapp.net/rsrc.php")));
        QVERIFY(backend.isWhatsAppUrl(QUrl("https://www.whatsapp.com/channel/abc")));
        QVERIFY(!backend.isWhatsAppUrl(QUrl("https://example.com/")));
        QVERIFY(!backend.isWhatsAppUrl(QUrl("https://notwhatsapp.com/")));
        QVERIFY(!backend.isWhatsAppUrl(QUrl("javascript:alert(1)")));
        QVERIFY(!backend.isWhatsAppUrl(QUrl("file:///etc/passwd")));
    }

    // A download with no dialog goes where a browser puts it.
    void downloadsGoToTheDownloadsFolder() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QCOMPARE(backend.downloadsFolder(), QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        QVERIFY(!backend.profileFolder().isEmpty());
        QCOMPARE(backend.profileFolder(), QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/oriel");
    }

    // A second launch, from the launcher or a notification, must reach the
    // process that already holds the login instead of starting another one.
    void aSecondLaunchFindsTheRunningInstance() {
        const QString name = "oriel-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy shown(&owner, &SingleInstance::showRequested);
        SingleInstance second(name);
        QVERIFY(!second.acquire());
        QTRY_COMPARE(shown.count(), 1);
    }

    void aBackgroundLaunchDoesNotShowTheRunningInstance() {
        const QString name = "oriel-background-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy shown(&owner, &SingleInstance::showRequested);
        SingleInstance background(name);
        QVERIFY(!background.acquire({}));
        SingleInstance interactive(name);
        QVERIFY(!interactive.acquire());
        QTRY_COMPARE(shown.count(), 1);
    }

    // A link launch hands the running instance one URL, not just a request
    // for the window.
    void aLinkFindsTheRunningInstance() {
        const QString name = "oriel-link-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy opened(&owner, &SingleInstance::openRequested);
        SingleInstance link(name);
        QVERIFY(!link.acquire("open https://web.whatsapp.com/send?phone=1234"));
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toUrl(), QUrl("https://web.whatsapp.com/send?phone=1234"));
    }

    // Each second-launch verb reaches the owning window as its own signal.
    void commandsReachTheRunningInstance() {
        const QString name = "oriel-command-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy shown(&owner, &SingleInstance::showRequested);
        QSignalSpy hidden(&owner, &SingleInstance::hideRequested);
        QSignalSpy toggled(&owner, &SingleInstance::toggleRequested);
        QSignalSpy composed(&owner, &SingleInstance::composeRequested);

        SingleInstance hide(name);
        QVERIFY(!hide.acquire(QStringLiteral("hide")));
        SingleInstance toggle(name);
        QVERIFY(!toggle.acquire(QStringLiteral("toggle")));
        SingleInstance compose(name);
        QVERIFY(!compose.acquire(QStringLiteral("compose")));

        QTRY_COMPARE(hidden.count(), 1);
        QTRY_COMPARE(toggled.count(), 1);
        QTRY_COMPARE(composed.count(), 1);
        QCOMPARE(shown.count(), 0);
    }

    // A link from anywhere becomes the page web.whatsapp.com understands,
    // and anything else is left alone.
    void whatsAppLinksBecomeWebPages() {
        const QUrl scheme = Backend::webWhatsAppUrl("whatsapp://send?phone=1234&text=hi");
        QCOMPARE(scheme.host(), QString("web.whatsapp.com"));
        QCOMPARE(scheme.path(), QString("/send"));
        QCOMPARE(QUrlQuery(scheme).queryItemValue("phone"), QString("1234"));
        QCOMPARE(QUrlQuery(scheme).queryItemValue("text"), QString("hi"));

        const QUrl wa = Backend::webWhatsAppUrl("https://wa.me/1234?text=hi%20there");
        QCOMPARE(wa.host(), QString("web.whatsapp.com"));
        QCOMPARE(wa.path(), QString("/send"));
        QCOMPARE(QUrlQuery(wa).queryItemValue("phone"), QString("1234"));
        QCOMPARE(QUrlQuery(wa).queryItemValue("text"), QString("hi there"));

        QCOMPARE(Backend::webWhatsAppUrl("https://api.whatsapp.com/send?phone=9").host(),
                 QString("web.whatsapp.com"));
        QCOMPARE(Backend::webWhatsAppUrl("https://web.whatsapp.com/").toString(),
                 QString("https://web.whatsapp.com/"));

        // Group and community invites are a code for WhatsApp Web's accept
        // page, whether they arrive as a link or the app scheme.
        QCOMPARE(Backend::webWhatsAppUrl("https://chat.whatsapp.com/ABC123").toString(),
                 QString("https://web.whatsapp.com/accept?code=ABC123"));
        QCOMPARE(Backend::webWhatsAppUrl("https://chat.whatsapp.com/ABC123/").toString(),
                 QString("https://web.whatsapp.com/accept?code=ABC123"));
        QCOMPARE(Backend::webWhatsAppUrl("whatsapp://chat?code=ABC123").toString(),
                 QString("https://web.whatsapp.com/accept?code=ABC123"));
        QVERIFY(!Backend::webWhatsAppUrl("https://chat.whatsapp.com/").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("whatsapp://chat").isValid());

        QVERIFY(!Backend::webWhatsAppUrl("https://example.com/").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("whatsapp://call?phone=9").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("wa.me/1234").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("").isValid());
    }

    // Extra path segments are not part of the number or invite code, and a
    // short link whose first segment is not a phone number or code is not a
    // link Oriel should guess at.
    void whatsAppLinksUseOnlyTheirFirstPathSegment() {
        QCOMPARE(Backend::webWhatsAppUrl("https://wa.me/1234/extra").toString(),
                 QString("https://web.whatsapp.com/send?phone=1234"));
        QCOMPARE(Backend::webWhatsAppUrl("https://chat.whatsapp.com/ABC123/extra").toString(),
                 QString("https://web.whatsapp.com/accept?code=ABC123"));
        QCOMPARE(Backend::webWhatsAppUrl("https://api.whatsapp.com/send/?phone=9").toString(),
                 QString("https://web.whatsapp.com/send?phone=9"));
        QVERIFY(!Backend::webWhatsAppUrl("https://wa.me/message/ABC123").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("https://wa.me/").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("https://chat.whatsapp.com/ABC%2F123").isValid());
        QVERIFY(!Backend::webWhatsAppUrl("https://chat.whatsapp.com/").isValid());

        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QVERIFY(backend.isWhatsAppUrl(QUrl("https://web.whatsapp.com./")));
    }

    void whatsAppLinksDoNotLetQueryParametersSmuggle() {
        const QUrl wa = Backend::webWhatsAppUrl("https://wa.me/1234?phone=999&text=hi%20there");
        QCOMPARE(QUrlQuery(wa).queryItemValue("phone"), QString("1234"));
        QCOMPARE(QUrlQuery(wa).queryItemValue("text"), QString("hi there"));

        const QUrl invite = Backend::webWhatsAppUrl("https://chat.whatsapp.com/ABC123?code=EVIL");
        QCOMPARE(invite.toString(), QString("https://web.whatsapp.com/accept?code=ABC123"));

        const QUrl oddCode = Backend::webWhatsAppUrl("https://chat.whatsapp.com/%3Cscript%3E");
        QVERIFY(!oddCode.isValid());
        const QUrl oddPhone = Backend::webWhatsAppUrl("https://wa.me/message/ABC123");
        QVERIFY(!oddPhone.isValid());
    }

    // A chat muted from a notification stays muted until Oriel quits, so the
    // state never leaks into a later session or a settings file.
    void mutedConversationsLastForTheSession() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QVERIFY(!backend.hasMutedConversations());
        backend.muteConversation("");
        QVERIFY(!backend.hasMutedConversations());
        backend.muteConversation("chat");
        backend.muteConversation("chat");
        QVERIFY(backend.hasMutedConversations());
        backend.unmuteConversations();
        QVERIFY(!backend.hasMutedConversations());
    }

    // The tray's unread badge reads WhatsApp's title, which leads with the
    // count in parentheses and nothing else.
    void unreadCountComesFromTheWindowTitle() {
        QCOMPARE(Backend::unreadCount("(3) WhatsApp"), 3);
        QCOMPARE(Backend::unreadCount("  (12) WhatsApp"), 12);
        QCOMPARE(Backend::unreadCount("(0) WhatsApp"), 0);
        QCOMPARE(Backend::unreadCount("WhatsApp"), 0);
        QCOMPARE(Backend::unreadCount("WhatsApp (3)"), 0);
        QCOMPARE(Backend::unreadCount("(99999999999999999999) WhatsApp"), 0);
    }

    // One hour of quiet, toggled from the tray; a second toggle lifts it.
    void trayMuteTogglesAnHourOfQuiet() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QVERIFY(!backend.muted());
        backend.toggleMute();
        QVERIFY(backend.muted());
        backend.toggleMute();
        QVERIFY(!backend.muted());
    }

    // The zoom a reader picks survives a restart, and never leaves the range
    // the shortcuts allow.
    void zoomIsRemembered() {
        QTemporaryDir dir;
        const QString settings = dir.filePath("settings.ini");
        {
            Backend backend(settings);
            QCOMPARE(backend.zoom(), 1.0);
            backend.setZoom(1.25);
            QCOMPARE(backend.zoom(), 1.25);
            backend.setZoom(9.0);
            QCOMPARE(backend.zoom(), 3.0);
            backend.setZoom(0.1);
            QCOMPARE(backend.zoom(), 0.5);
            backend.setZoom(1.5);
        }
        Backend reopened(settings);
        QCOMPARE(reopened.zoom(), 1.5);
    }

    void zoomRejectsNonFiniteValues() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        backend.setZoom(1.5);
        backend.setZoom(qQNaN());
        QCOMPARE(backend.zoom(), 1.5);
        backend.setZoom(std::numeric_limits<qreal>::infinity());
        QCOMPARE(backend.zoom(), 1.5);
        backend.setZoom(-std::numeric_limits<qreal>::infinity());
        QCOMPARE(backend.zoom(), 1.5);

        // A corrupt saved value falls back to 100%, not to the smallest zoom.
        const QString settings = dir.filePath("corrupt.ini");
        QVERIFY(write(settings, "zoom=not-a-number\n"));
        Backend corrupt(settings);
        QCOMPARE(corrupt.zoom(), 1.0);
        QVERIFY(write(settings, "zoom=99\n"));
        Backend huge(settings);
        QCOMPARE(huge.zoom(), 3.0);
    }

    // WhatsApp's title says whether this browser is linked, which is how Oriel
    // knows when to ask for the phone.
    void sessionTitlesAreRecognized() {
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"));
        QVERIFY(backend.titleIsLinked("WhatsApp"));
        QVERIFY(backend.titleIsLinked("(3) WhatsApp"));
        QVERIFY(backend.titleIsLinked("  (12) WhatsApp  "));
        QVERIFY(!backend.titleIsLinked("WhatsApp Web"));
        QVERIFY(!backend.titleIsLinked(""));
        QVERIFY(backend.titleIsLogin("WhatsApp Web"));
        QVERIFY(!backend.titleIsLogin("WhatsApp"));
        QVERIFY(!backend.titleIsLogin("(3) WhatsApp"));
    }

    // Setup adds its line only when no uncommented one exists, so running it
    // twice, or after a hand edit, changes nothing.
    void setupSeesAnExistingAutostart() {
        QVERIFY(hasOrielAutostart("o.launch_on_start(\"oriel --background\")\n"));
        QVERIFY(hasOrielAutostart("  o.launch_on_start('oriel')\n"));
        QVERIFY(!hasOrielAutostart("-- o.launch_on_start(\"oriel --background\")\n"));
        QVERIFY(!hasOrielAutostart("o.launch_on_start(\"my-service\")\n"));
        QVERIFY(!hasOrielAutostart(""));
    }

    // An installation from before the rename is moved to Oriel's line instead
    // of collecting a second autostart entry for a binary that is gone.
    void setupReplacesTheOldName() {
        QCOMPARE(mergeOrielAutostart("o.launch_on_start(\"relay --background\")\n"),
                 QString("o.launch_on_start(\"oriel --background\")\n"));
        QCOMPARE(mergeOrielAutostart("  o.launch_on_start('relay')\n"),
                 QString("  o.launch_on_start(\"oriel --background\")\n"));

        const QString commented = "-- o.launch_on_start(\"relay --background\")\n";
        const QString mergedCommented = mergeOrielAutostart(commented);
        QVERIFY(mergedCommented.startsWith(commented));
        QVERIFY(mergedCommented.contains("oriel --background"));

        const QString current = "o.launch_on_start(\"oriel --background\")\n";
        QCOMPARE(mergeOrielAutostart(current), current);
        QCOMPARE(mergeOrielAutostart(""),
                 QString("o.launch_on_start(\"oriel --background\")\n"));
    }

    void setupMergeHandlesCommentsAndMultipleLegacyLines() {
        // A command that merely starts with the same letters is not Oriel.
        QVERIFY(!hasOrielAutostart("o.launch_on_start(\"oriel-other\")\n"));
        QVERIFY(!hasOrielAutostart("o.launch_on_start(\"oriel_helper\")\n"));
        QVERIFY(hasOrielAutostart("o.launch_on_start(\"oriel --background\")\n"));
        QVERIFY(hasOrielAutostart("  o.launch_on_start('oriel')\n"));

        // Lines inside a Lua block comment ask for nothing.
        QVERIFY(!hasOrielAutostart("--[[\no.launch_on_start(\"oriel --background\")\n]]\n"));
        QVERIFY(!hasOrielAutostart("--[=[\no.launch_on_start(\"oriel --background\")\n]=]\n"));
        QVERIFY(hasOrielAutostart("--[[ one line ]]\no.launch_on_start(\"oriel --background\")\n"));

        const QString other = "o.launch_on_start(\"oriel-other\")\n";
        const QString mergedOther = mergeOrielAutostart(other);
        QVERIFY(mergedOther.startsWith(other));
        QVERIFY(mergedOther.contains("o.launch_on_start(\"oriel --background\")"));

        const QString twoLegacy = "o.launch_on_start(\"relay --background\")\n"
                                  "  o.launch_on_start('relay')\n";
        QCOMPARE(mergeOrielAutostart(twoLegacy), QString("o.launch_on_start(\"oriel --background\")\n"));
        const QString crlfLegacy = "o.launch_on_start(\"relay --background\")\r\n";
        QCOMPARE(mergeOrielAutostart(crlfLegacy), QString("o.launch_on_start(\"oriel --background\")\r\n"));
        QVERIFY(hasOrielAutostart("o.launch_on_start(\"oriel --background\")\r\n"));

        const QString blockedLegacy = "--[[\no.launch_on_start(\"relay --background\")\n]]\n";
        const QString mergedBlocked = mergeOrielAutostart(blockedLegacy);
        QVERIFY(mergedBlocked.startsWith(blockedLegacy));
        QVERIFY(mergedBlocked.contains("o.launch_on_start(\"oriel --background\")"));

        const QString inlineBlocked = "local x = 1 --[[\no.launch_on_start(\"oriel --background\")\n]]\n";
        QVERIFY(!hasOrielAutostart(inlineBlocked));
        const QString inlineLegacy = "local x = 1 --[[\no.launch_on_start(\"relay --background\")\n]]\n";
        const QString mergedInlineLegacy = mergeOrielAutostart(inlineLegacy);
        QVERIFY(mergedInlineLegacy.startsWith(inlineLegacy));
        QVERIFY(mergedInlineLegacy.contains("o.launch_on_start(\"oriel --background\")"));
    }

    // The rename copies Relay's browser profile and settings while the new
    // names are still empty, so a linked WhatsApp session survives.
    void renameImportsTheLegacyProfile() {
        QTemporaryDir dir;
        const QString legacy = dir.path() + "/legacy";
        const QString profile = dir.path() + "/oriel";
        QVERIFY(QDir().mkpath(legacy + "/storage"));
        QVERIFY(QDir().mkpath(legacy + "/cache"));
        QVERIFY(write(legacy + "/storage/Cookies", "legacy cookies"));
        QVERIFY(write(legacy + "/cache/data", "legacy cache"));
        QVERIFY(QFile::setPermissions(legacy + "/storage", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(legacy + "/cache", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(QFile::setPermissions(legacy + "/storage/Cookies",
                                      QFile::ReadOwner | QFile::WriteOwner));
        const QFile::Permissions preserved = QFileInfo(legacy + "/storage/Cookies").permissions();
        const QString legacySettings = dir.path() + "/legacy.conf";
        QVERIFY(write(legacySettings, "[General]\nhintDismissed=true\n"));
        const QString settings = dir.path() + "/oriel/oriel.conf";

        importLegacyRelayData(legacy, profile, legacySettings, settings);

        QFile cookies(profile + "/storage/Cookies");
        QVERIFY(cookies.open(QIODevice::ReadOnly));
        QCOMPARE(cookies.readAll(), QByteArray("legacy cookies"));
        QVERIFY(QFileInfo::exists(profile + "/cache/data"));
        for (const QString &folder : {profile + "/storage", profile + "/cache"}) {
            const QFile::Permissions mode = QFileInfo(folder).permissions();
            QVERIFY(mode & QFile::ReadOwner);
            QVERIFY(mode & QFile::ExeOwner);
            QCOMPARE(mode & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
                             | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther),
                     QFile::Permissions());
        }
        QCOMPARE(QFileInfo(profile + "/storage/Cookies").permissions() & preserved, preserved);
        QFile saved(settings);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("[General]\nhintDismissed=true\n"));
    }

    void renameKeepsALinkedProfile() {
        QTemporaryDir dir;
        const QString legacy = dir.path() + "/legacy";
        const QString profile = dir.path() + "/oriel";
        QVERIFY(QDir().mkpath(legacy + "/storage"));
        QVERIFY(QDir().mkpath(profile + "/storage"));
        QVERIFY(write(legacy + "/storage/Cookies", "old"));
        QVERIFY(write(profile + "/storage/Cookies", "new"));
        const QString legacySettings = dir.path() + "/legacy.conf";
        const QString settings = dir.path() + "/oriel/oriel.conf";
        QVERIFY(write(legacySettings, "old"));
        QVERIFY(write(settings, "new"));

        importLegacyRelayData(legacy, profile, legacySettings, settings);

        QFile cookies(profile + "/storage/Cookies");
        QVERIFY(cookies.open(QIODevice::ReadOnly));
        QCOMPARE(cookies.readAll(), QByteArray("new"));
        QFile saved(settings);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("new"));
    }

    void renameSkipsSymlinks() {
        QTemporaryDir dir;
        const QString legacy = dir.path() + "/legacy";
        const QString profile = dir.path() + "/oriel";
        QVERIFY(QDir().mkpath(legacy + "/storage"));
        QVERIFY(write(legacy + "/storage/Cookies", "legacy cookies"));
        const bool linked = QFile::link(legacy, legacy + "/storage/loop");
        importLegacyRelayData(legacy, profile, {}, {});
        QFile cookies(profile + "/storage/Cookies");
        QVERIFY(cookies.open(QIODevice::ReadOnly));
        QCOMPARE(cookies.readAll(), QByteArray("legacy cookies"));
        if (linked)
            QVERIFY(!QFileInfo::exists(profile + "/storage/loop"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeResolvesOlderColorNames() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "bg = \"#fafafa\"\n"
                                                         "fg = \"#202020\"\n"
                                                         "color1 = \"#aa0000\"\n"
                                                         "color4 = \"#112233\"\n"
                                                         "color8 = \"#667788\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QCOMPARE(theme.colors().value("dark_foreground").value<QColor>(), QColor("#667788"));
        QCOMPARE(theme.colors().value("muted").value<QColor>(), QColor("#667788"));
        QCOMPARE(theme.colors().value("selection").value<QColor>(), QColor("#667788"));
        QVERIFY(theme.light());
    }

    void themeFollowsPaletteReplacement() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        const QString path = dir.path() + "/theme/colors.toml";
        QVERIFY(write(path, "mode = \"dark\"\naccent = \"#112233\"\n"));
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QVERIFY(!theme.light());

        // A theme switch writes a replacement file; the watcher re-arms.
        QVERIFY(write(path, "mode = \"light\"\naccent = \"#445566\"\nbackground = \"#fafafa\"\n"));
        QTRY_COMPARE(theme.accent(), QColor("#445566"));
        QVERIFY(theme.light());
        QCOMPARE(theme.background(), QColor("#fafafa"));
    }

    void themeUnreadableFileFallsBack() {
#ifdef Q_OS_UNIX
        if (::geteuid() == 0)
            QSKIP("root can read a mode 000 file");
#endif
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        const QString path = dir.path() + "/theme/colors.toml";
        QVERIFY(write(path, "accent = \"#112233\"\nbackground = \"#fafafa\"\n"));
        QVERIFY(QFile::setPermissions(path, QFile::Permissions()));
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.background(), QColor("#0e0e10"));
        QVERIFY(!theme.light());
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void translatorCoversPluralEdgesAndRegistry() {
        QTemporaryDir languageDir;
        const QString languageFile = languageDir.filePath("language");
        QVERIFY(write(languageFile, "\xEF\xBB\xBFpt-br\nignored\n"));
        QCOMPARE(Translator::readLanguage(languageFile), QString("pt-BR"));
        QVERIFY(write(languageFile, "not-a-language\n"));
        QCOMPARE(Translator::readLanguage(languageFile), QString("en"));
        QVERIFY(write(languageFile, "da\n"));
        QCOMPARE(Translator::readLanguage(languageFile), QString("da"));

        QCOMPARE(Translator::pluralCategory("ar", 0), QString("zero"));
        QCOMPARE(Translator::pluralCategory("ar", 1), QString("one"));
        QCOMPARE(Translator::pluralCategory("ar", 2), QString("two"));
        QCOMPARE(Translator::pluralCategory("ar", 3), QString("few"));
        QCOMPARE(Translator::pluralCategory("ar", 11), QString("many"));
        QCOMPARE(Translator::pluralCategory("ar", 100), QString("other"));
        QCOMPARE(Translator::pluralCategory("fil", 14), QString("other"));
        QCOMPARE(Translator::pluralCategory("fil", 15), QString("one"));
        QCOMPARE(Translator::pluralCategory("lv", 10), QString("zero"));
        QCOMPARE(Translator::pluralCategory("lv", 11), QString("zero"));
        QCOMPARE(Translator::pluralCategory("lv", 21), QString("one"));
        QCOMPARE(Translator::pluralCategory("lv", 22), QString("other"));
        QCOMPARE(Translator::pluralCategory("ga", 0), QString("other"));
        QCOMPARE(Translator::pluralCategory("ga", 3), QString("few"));
        QCOMPARE(Translator::pluralCategory("ga", 7), QString("many"));
        QCOMPARE(Translator::pluralCategory("ga", 11), QString("other"));
        QCOMPARE(Translator::pluralCategory("ru", -21), QString("one"));
        QCOMPARE(Translator::pluralCategory("ru", std::numeric_limits<long long>::min()), QString("many"));

        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("default/i18n"));
        const bool wrote = write(dir.path() + "/default/i18n/locales.json",
                                 R"({"xx": {"formatLocale": "ar-AE"}})");
        const bool hadOld = qEnvironmentVariableIsSet("OMARCHY_PATH");
        const QByteArray old = qgetenv("OMARCHY_PATH");
        qputenv("OMARCHY_PATH", dir.path().toUtf8());
        const QLocale locale = Translator::formatLocale("xx");
        if (hadOld)
            qputenv("OMARCHY_PATH", old);
        else
            qunsetenv("OMARCHY_PATH");
        QVERIFY(wrote);
        QCOMPARE(locale.name(), QString("ar_AE"));
        QCOMPARE(locale.textDirection(), Qt::RightToLeft);

        // The default language path follows XDG_CONFIG_HOME like Omarchy does.
        const QByteArray oldConfig = qgetenv("XDG_CONFIG_HOME");
        const bool hadConfig = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
        const bool languageWrote = QDir().mkpath(dir.path() + "/omarchy")
            && write(dir.path() + "/omarchy/language", "da\n");
        const Translator xdgTranslator(QString(), dir.path());
        const QString xdgLanguage = xdgTranslator.language();
        if (hadConfig)
            qputenv("XDG_CONFIG_HOME", oldConfig);
        else
            qunsetenv("XDG_CONFIG_HOME");
        QVERIFY(languageWrote);
        QCOMPARE(xdgLanguage, QString("da"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void fragmentedSingleInstanceRequestIsNotLost() {
        const QString name = "oriel-fragmented-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy toggled(&owner, &SingleInstance::toggleRequested);
        QLocalSocket client;
        client.connectToServer(name);
        QVERIFY(client.waitForConnected(1000));
        client.write("tog");
        client.flush();
        QTest::qWait(150);
        client.write("gle\n");
        client.flush();
        QTRY_COMPARE(toggled.count(), 1);
    }

    void singleInstanceRejectsForeignLinksAndHugeRequests() {
        const QString name = "oriel-security-tests-" + QString::number(QCoreApplication::applicationPid());
        SingleInstance owner(name);
        QVERIFY(owner.acquire());
        QSignalSpy opened(&owner, &SingleInstance::openRequested);
        QSignalSpy toggled(&owner, &SingleInstance::toggleRequested);
        const auto sendRaw = [&name](const QByteArray &payload) {
            QLocalSocket client;
            client.connectToServer(name);
            if (!client.waitForConnected(1000))
                return false;
            client.write(payload);
            client.flush();
            client.waitForBytesWritten(500);
            QTest::qWait(30);
            return true;
        };
        QVERIFY(sendRaw("open file:///etc/passwd\n"));
        QVERIFY(sendRaw("open javascript:alert(1)\n"));
        QVERIFY(sendRaw("open https://example.com/\n"));
        QTest::qWait(150);
        QCOMPARE(opened.count(), 0);

        QVERIFY(sendRaw("open https://wa.me/1234\n"));
        QTRY_COMPARE(opened.count(), 1);
        QCOMPARE(opened.first().first().toUrl(), QUrl("https://web.whatsapp.com/send?phone=1234"));

        QVERIFY(sendRaw(QByteArray(20000, 'a')));
        QVERIFY(sendRaw("toggle\n"));
        QTRY_COMPARE(toggled.count(), 1);
        QCOMPARE(opened.count(), 1);
    }

    void singleInstanceSocketIsPrivateToTheUser() {
        QTemporaryDir dir;
        const QString path = dir.filePath("oriel.sock");
        SingleInstance owner(path);
        QVERIFY(owner.acquire());
        const QFileInfo socket(path);
        QVERIFY(socket.exists());
        const QFile::Permissions shared = QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
                                          | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther;
        QCOMPARE(socket.permissions() & shared, QFile::Permissions());
    }

    void notificationRepliesOutOfOrderKeepTheNewestToast() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        QString dismissLog;
        const QString dismiss = fakeDismiss(dir.path(), &dismissLog);
        Backend backend(dir.filePath("settings.ini"), nullptr, dismiss);
        QSignalSpy clicked(&backend, &Backend::notificationClicked);

        QVERIFY(backend.notifyMessage("Alice", "one", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        QVERIFY(backend.notifyMessage("Alice", "two", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 2);

        // The newer send's reply arrives first, then the older one.
        service.fake.reply(1, 202);
        QTest::qWait(80);
        service.fake.reply(0, 101);
        QTRY_VERIFY(service.fake.closed.contains(101));
        QVERIFY(!service.fake.closed.contains(202));

        service.fake.emitAction(202, "default");
        QTRY_COMPARE(clicked.count(), 1);
        QCOMPARE(clicked.first().first().toString(), QString("chat-1"));
        service.fake.emitAction(101, "default");
        QTest::qWait(100);
        QCOMPARE(clicked.count(), 1);
    }

    void clearingNotificationsDropsInFlightReplies() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        QString dismissLog;
        const QString dismiss = fakeDismiss(dir.path(), &dismissLog);
        Backend backend(dir.filePath("settings.ini"), nullptr, dismiss);
        QSignalSpy clicked(&backend, &Backend::notificationClicked);
        QSignalSpy closed(&backend, &Backend::notificationClosed);

        QVERIFY(backend.notifyMessage("Alice", "hidden", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        backend.clearNotifications();
        service.fake.reply(0, 301);
        QTRY_VERIFY(service.fake.closed.contains(301));
        QTRY_COMPARE(closed.count(), 1);
        QCOMPARE(closed.first().first().toString(), QString("chat-1"));

        service.fake.emitAction(301, "default");
        QTest::qWait(100);
        QCOMPARE(clicked.count(), 0);
        QVERIFY(linesOf(dismissLog).isEmpty());
    }

    void replacingAConversationForgetsTheOldSummary() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        QString dismissLog;
        const QString dismiss = fakeDismiss(dir.path(), &dismissLog);
        Backend backend(dir.filePath("settings.ini"), nullptr, dismiss);

        QVERIFY(backend.notifyMessage("First", "one", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        service.fake.reply(0, 401);
        QTest::qWait(150);

        QVERIFY(backend.notifyMessage("Second", "two", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 2);
        QCOMPARE(service.fake.calls.at(1).replaces, 401u);
        service.fake.reply(1, 402);
        QTest::qWait(100);

        backend.clearNotifications();
        QTRY_VERIFY(!linesOf(dismissLog).isEmpty());
        QCOMPARE(linesOf(dismissLog), QStringList{"Second"});
        QTRY_VERIFY(service.fake.closed.contains(402));
        QVERIFY(!service.fake.closed.contains(401));
    }

    void closingOrActingOnStatusToastClearsIt() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        QString dismissLog;
        const QString dismiss = fakeDismiss(dir.path(), &dismissLog);
        Backend backend(dir.filePath("settings.ini"), nullptr, dismiss);

        backend.notifyLinkNeeded();
        QTRY_COMPARE(service.fake.calls.size(), 1);
        service.fake.reply(0, 501);
        QTest::qWait(100);
        service.fake.emitClosed(501, 1);
        QTest::qWait(100);
        backend.clearNotifications();
        QTest::qWait(100);
        QVERIFY(service.fake.closed.isEmpty());
        QVERIFY(linesOf(dismissLog).isEmpty());

        QSignalSpy shown(&backend, &Backend::showRequested);
        backend.notifyOffline();
        QTRY_COMPARE(service.fake.calls.size(), 2);
        service.fake.reply(1, 502);
        QTest::qWait(100);
        service.fake.emitAction(502, "default");
        QTRY_COMPARE(shown.count(), 1);
        QTRY_VERIFY(service.fake.closed.contains(502));
        const qsizetype closedBeforeClear = service.fake.closed.size();
        backend.clearNotifications();
        QTest::qWait(100);
        QVERIFY(linesOf(dismissLog).isEmpty());
        QCOMPARE(service.fake.closed.size(), closedBeforeClear);
    }

    void mutedNotificationsAreSkippedAndReported() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        QTemporaryDir dir;
        QString dismissLog;
        const QString dismiss = fakeDismiss(dir.path(), &dismissLog);
        Backend backend(dir.filePath("settings.ini"), nullptr, dismiss);

        backend.toggleMute();
        QVERIFY(!backend.notifyMessage("Alice", "quiet", "chat-1", ""));
        QTest::qWait(30);
        QCOMPARE(service.fake.calls.size(), 0);
        backend.toggleMute();

        QVERIFY(backend.notifyMessage("Alice", "loud", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        backend.muteConversation("chat-1");
        QVERIFY(!backend.notifyMessage("Alice", "quiet again", "chat-1", ""));
        QTest::qWait(30);
        QCOMPARE(service.fake.calls.size(), 1);

        // An untagged notification is muted by its conversation title.
        backend.muteConversation("title:Bob");
        QVERIFY(!backend.notifyMessage("Bob", "quiet", "oriel-1", ""));
        QVERIFY(backend.notifyMessage("Carol", "loud", "oriel-2", ""));
        QTRY_COMPARE(service.fake.calls.size(), 2);
    }

    void mutingClosesAnInFlightNotification() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"), nullptr, QStringLiteral("/bin/true"));
        QVERIFY(backend.notifyMessage("Alice", "before mute", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        backend.toggleMute();
        QVERIFY(!backend.notifyMessage("Alice", "while muted", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        service.fake.reply(0, 801);
        QTRY_VERIFY(service.fake.closed.contains(801));
    }

    void failedNotificationSendClosesThePageNotification() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.failNotify = true;
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"), nullptr, QStringLiteral("/bin/true"));
        QSignalSpy closed(&backend, &Backend::notificationClosed);
        QVERIFY(backend.notifyMessage("Alice", "hi", "chat-1", ""));
        QTRY_COMPARE(closed.count(), 1);
        QCOMPARE(closed.first().first().toString(), QString("chat-1"));
    }

    void failedReplacementClosesTheOldToast() {
        NotificationService service;
        if (!service.active)
            QSKIP("no private session bus for the fake notification daemon");
        service.fake.autoReply = false;
        QTemporaryDir dir;
        Backend backend(dir.filePath("settings.ini"), nullptr, QStringLiteral("/bin/true"));
        QSignalSpy clicked(&backend, &Backend::notificationClicked);
        QSignalSpy closed(&backend, &Backend::notificationClosed);

        QVERIFY(backend.notifyMessage("Alice", "one", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 1);
        service.fake.reply(0, 701);
        QTest::qWait(150);
        service.fake.failNotify = true;
        QVERIFY(backend.notifyMessage("Alice", "two", "chat-1", ""));
        QTRY_COMPARE(service.fake.calls.size(), 2);
        QCOMPARE(service.fake.calls.at(1).replaces, 701u);
        QTRY_COMPARE(closed.count(), 1);
        QTRY_VERIFY(service.fake.closed.contains(701));

        service.fake.emitAction(701, "default");
        QTest::qWait(100);
        QCOMPARE(clicked.count(), 0);
    }

    void headlessCommandsAndSetupWorkWithoutADisplay() {
        const QString binary = QCoreApplication::applicationDirPath() + "/oriel";
        QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString home = dir.filePath("home");
        const QString config = dir.filePath("config");
        const QString data = dir.filePath("data");
        QVERIFY(QDir().mkpath(home));
        QVERIFY(QDir().mkpath(config));
        QVERIFY(QDir().mkpath(data));
        const QString fakeBin = fakeSetupBin(dir.filePath("bin"));
        const QString path = fakeBin + ":" + QProcessEnvironment::systemEnvironment().value("PATH");
        const QProcessEnvironment env = cleanDisplayEnv(home, config, data, path);

        for (const QString &flag : {QStringLiteral("--version"), QStringLiteral("-v")}) {
            const ProcessResult result = runProcess(binary, {flag}, env);
            QVERIFY(result.finished);
            QCOMPARE(result.exitStatus, QProcess::NormalExit);
            QCOMPARE(result.exitCode, 0);
            QVERIFY2(result.out.contains("Oriel 0.1.0"), qPrintable(result.out + result.err));
        }
        for (const QString &flag : {QStringLiteral("--help"), QStringLiteral("-h")}) {
            const ProcessResult result = runProcess(binary, {flag}, env);
            QVERIFY(result.finished);
            QCOMPARE(result.exitStatus, QProcess::NormalExit);
            QCOMPARE(result.exitCode, 0);
            QVERIFY(result.out.contains("Usage: oriel"));
            QVERIFY(result.out.contains("--setup"));
        }

        const QString autostart = config + "/hypr/autostart.lua";
        ProcessResult result = runProcess(binary, {QStringLiteral("--setup")}, env);
        QVERIFY(result.finished);
        QCOMPARE(result.exitStatus, QProcess::NormalExit);
        QCOMPARE(result.exitCode, 0);
        QVERIFY2(result.out.contains("Set Oriel's background start"), qPrintable(result.out + result.err));
        {
            QFile file(autostart);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(QString::fromUtf8(file.readAll()),
                     QString("o.launch_on_start(\"oriel --background\")\n"));
        }
        result = runProcess(binary, {QStringLiteral("--setup")}, env);
        QVERIFY(result.finished);
        QCOMPARE(result.exitCode, 0);
        QVERIFY(result.out.contains("already set"));
        QFile file(autostart);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()).count("o.launch_on_start"), 1);
        file.close();

        // A dotfiles symlink is written through, not replaced by a file; the
        // target's group and mode survive the atomic save.
        QVERIFY(QFile::remove(autostart));
        const QString target = dir.filePath("dotfiles-autostart.lua");
        QVERIFY(write(target, "old\n"));
        QVERIFY(QFile::link(target, autostart));
        QVERIFY(QFile::setPermissions(target, QFile::ReadOwner | QFile::WriteOwner));
#ifdef Q_OS_UNIX
        gid_t groups[64];
        gid_t sharedGroup = 0;
        const int groupCount = ::getgroups(64, groups);
        for (int i = 0; i < groupCount; ++i) {
            if (groups[i] != ::getegid()) {
                sharedGroup = groups[i];
                break;
            }
        }
        const QByteArray encodedTarget = QFile::encodeName(target);
        const bool shared = sharedGroup != 0
            && ::chown(encodedTarget.constData(), static_cast<uid_t>(-1), sharedGroup) == 0;
        if (shared)
            QCOMPARE(QFileInfo(target).groupId(), static_cast<uint>(sharedGroup));
#endif
        result = runProcess(binary, {QStringLiteral("--setup")}, env);
        QVERIFY(result.finished);
        QCOMPARE(result.exitCode, 0);
        QVERIFY(QFileInfo(autostart).isSymLink());
        {
            QFile saved(target);
            QVERIFY(saved.open(QIODevice::ReadOnly));
            const QString text = QString::fromUtf8(saved.readAll());
            QVERIFY(text.startsWith("old\n"));
            QVERIFY(text.contains("o.launch_on_start(\"oriel --background\")"));
        }
        const QFile::Permissions savedPermissions = QFileInfo(target).permissions();
        QVERIFY(savedPermissions & QFile::ReadOwner);
        QVERIFY(savedPermissions & QFile::WriteOwner);
        QCOMPARE(savedPermissions & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup
                                     | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther),
                 QFile::Permissions());
#ifdef Q_OS_UNIX
        if (shared)
            QCOMPARE(QFileInfo(target).groupId(), static_cast<uint>(sharedGroup));
#endif
    }

    void setupFailsCleanlyOnUnreadableOrReadOnlyAutostart() {
#ifdef Q_OS_UNIX
        if (::geteuid() == 0)
            QSKIP("root can read unreadable files and write read-only directories");
#endif
        const QString binary = QCoreApplication::applicationDirPath() + "/oriel";
        QVERIFY2(QFileInfo::exists(binary), qPrintable(binary));
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString home = dir.filePath("home");
        const QString config = dir.filePath("config");
        const QString data = dir.filePath("data");
        QVERIFY(QDir().mkpath(home));
        QVERIFY(QDir().mkpath(config));
        QVERIFY(QDir().mkpath(data));
        const QString fakeBin = fakeSetupBin(dir.filePath("bin"));
        const QString path = fakeBin + ":" + QProcessEnvironment::systemEnvironment().value("PATH");
        const QProcessEnvironment env = cleanDisplayEnv(home, config, data, path);
        const QString folder = config + "/hypr";
        const QString autostart = folder + "/autostart.lua";
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(write(autostart, "locked\n"));
        QVERIFY(QFile::setPermissions(autostart, QFile::Permissions()));
        ProcessResult result = runProcess(binary, {QStringLiteral("--setup")}, env);
        QVERIFY(QFile::setPermissions(autostart, QFile::ReadOwner | QFile::WriteOwner));
        QVERIFY(result.finished);
        QVERIFY2(result.exitCode != 0, qPrintable(result.out));
        QVERIFY2(result.out.contains("Could not read"), qPrintable(result.out));
        {
            QFile file(autostart);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray("locked\n"));
        }

        // An existing writable file in a directory that cannot hold a temp file
        // must not be truncated by the failed save.
        QVERIFY(write(autostart, "kept\n"));
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::ExeOwner
                                                 | QFile::ReadGroup | QFile::ExeGroup));
        result = runProcess(binary, {QStringLiteral("--setup")}, env);
        QVERIFY(QFile::setPermissions(folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(result.finished);
        QVERIFY2(result.exitCode != 0, qPrintable(result.out));
        QVERIFY2(result.out.contains("Could not write"), qPrintable(result.out));
        {
            QFile file(autostart);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), QByteArray("kept\n"));
        }
    }

    // The web view is off: this is the native chrome around it, which is what
    // an offscreen test can hold steady without Chromium, a display, or a
    // network. Main.qml itself never imports QtWebEngine.
    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(dir.path() + "/settings.ini");
        backend.setWebEnabled(false);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // The app names itself before the page has a title of its own.
        QCOMPARE(window->title(), QString("Oriel"));

        // A forwarded link has an entry point even while the page is off.
        QVERIFY(QMetaObject::invokeMethod(
            window, "openWhatsAppUrl",
            Q_ARG(QVariant, QVariant::fromValue(QUrl("https://web.whatsapp.com/send?phone=1")))));
        QVERIFY(QMetaObject::invokeMethod(window, "focusComposer"));

        // The first-run hint is on screen, and its button is what dismisses it.
        auto *hint = item(window->contentItem(), "hint");
        QVERIFY(hint);
        QVERIFY(hint->isVisible());
        auto *dismiss = item(window->contentItem(), "hintDismiss");
        QVERIFY(dismiss);
        const QPointF center = dismiss->mapToScene(QPointF(dismiss->width() / 2, dismiss->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, center.toPoint());
        QTRY_VERIFY(backend.hintDismissed());
        QTRY_VERIFY(!hint->isVisible());

        // F1 opens the shortcuts, and Escape lets go of them.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        // Ctrl+? is the same overlay for a keyboard that has no function keys.
        QTest::keyClick(window, Qt::Key_Question, Qt::ControlModifier);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        // Closing hides the window and keeps the process (and its page) alive,
        // which is what makes the next launch instant.
        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        QTRY_VERIFY(!window->isVisible());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void windowRetranslatesWhenTheLanguageChanges() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend(dir.filePath("settings.ini"));
        backend.setWebEnabled(false);

        const QString hintText = QStringLiteral("On your phone, open WhatsApp, go to Linked devices, and scan the code here.");
        QVERIFY(write(dir.path() + "/da.json", QJsonDocument(QJsonObject{{hintText, QStringLiteral("Danske ord")}})
                                                   .toJson(QJsonDocument::Compact)));

        QQmlApplicationEngine engine;
        QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(itemHasText(window->contentItem(), hintText));

        QVERIFY(write(dir.path() + "/language", "da\n"));
        QTRY_COMPARE(translator.language(), QString("da"));
        QTRY_VERIFY(itemHasText(window->contentItem(), QStringLiteral("Danske ord")));
        QVERIFY(write(dir.path() + "/language", "en\n"));
        QTRY_VERIFY(itemHasText(window->contentItem(), hintText));
        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OrielTests)
#include "oriel_tests.moc"
