#include <QDBusConnection>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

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
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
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
        const QString legacySettings = dir.path() + "/legacy.conf";
        QVERIFY(write(legacySettings, "[General]\nhintDismissed=true\n"));
        const QString settings = dir.path() + "/oriel/oriel.conf";

        importLegacyRelayData(legacy, profile, legacySettings, settings);

        QFile cookies(profile + "/storage/Cookies");
        QVERIFY(cookies.open(QIODevice::ReadOnly));
        QCOMPARE(cookies.readAll(), QByteArray("legacy cookies"));
        QVERIFY(QFileInfo::exists(profile + "/cache/data"));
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
};

QTEST_MAIN(OrielTests)
#include "oriel_tests.moc"
