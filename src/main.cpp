// Oriel — WhatsApp Web in a native Omarchy window.

#include <QtWebEngineQuick/QtWebEngineQuick>

#include <QApplication>
#include <QAction>
#include <QDir>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <memory>

#include "app/notificationicons.h"
#include "app/screenshare.h"
#include "backend.h"
#include "migration.h"
#include "setup.h"
#include "singleinstance.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // --version and --help must answer before QApplication tries to open a
    // display, so they work over SSH and in scripts with no session.
    QStringList rawArguments;
    rawArguments.reserve(argc);
    for (int i = 0; i < argc; ++i)
        rawArguments << QString::fromLocal8Bit(argv[i]);
    if (rawArguments.contains(QStringLiteral("--version")) || rawArguments.contains(QStringLiteral("-v"))) {
        QTextStream(stdout) << "Oriel 0.1.0\n";
        return 0;
    }
    if (rawArguments.contains(QStringLiteral("--help")) || rawArguments.contains(QStringLiteral("-h"))) {
        QTextStream(stdout)
            << "Oriel — WhatsApp Web in a native window.\n\n"
               "Usage: oriel [option] [whatsapp-link]\n\n"
               "  oriel                 open Oriel, or bring it forward\n"
               "  oriel --background    load WhatsApp out of sight\n"
               "  oriel --toggle        show Oriel, or hide it when it is in front\n"
               "  oriel --hide          hide the window\n"
               "  oriel --compose       show Oriel and focus the message box\n"
               "  oriel --setup         register the whatsapp:// handler and autostart\n"
               "  oriel --version       print the version\n"
               "  oriel --help          print this help\n";
        return 0;
    }

    // A look run is a separate, short-lived process: it must draw its own
    // window even while the user's Oriel is still running in the background.
    const bool looking = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");

    // `oriel --setup` only registers the app with the desktop; it is not a
    // launch, so it works whether or not Oriel is already running, and it
    // needs no display.
    if (!looking && rawArguments.contains(QStringLiteral("--setup"))) {
        QCoreApplication setupApp(argc, argv);
        QCoreApplication::setApplicationName("oriel");
        QCoreApplication::setOrganizationName("oriel");
        QCoreApplication::setApplicationVersion("0.1.0");
        return runOrielSetup();
    }

    // A look run must not touch the real Chromium profile, settings, or
    // notification icon cache while the user's Oriel may be using them.
    std::unique_ptr<QTemporaryDir> lookData;
    if (looking) {
        lookData = std::make_unique<QTemporaryDir>();
        if (lookData->isValid()) {
            for (const char *name : {"XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"}) {
                const QString path = lookData->filePath(QString::fromLatin1(name).toLower());
                QDir().mkpath(path);
                qputenv(name, path.toUtf8());
            }
        }
    }

    // WhatsApp Web's calls gate on SharedArrayBuffer, which Chromium exposes
    // only to cross-origin-isolated pages. WhatsApp serves COOP:
    // same-origin-allow-popups, which does not isolate the page, so the
    // buffer stays undefined and WhatsApp calls the browser unsupported.
    // The feature flag enables it for this app's single site; every other
    // link leaves for the user's browser. Flags set by the user are kept.
    QByteArray chromiumFlags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    if (!chromiumFlags.contains("SharedArrayBuffer")) {
        if (!chromiumFlags.isEmpty())
            chromiumFlags += ' ';
        chromiumFlags += "--enable-features=SharedArrayBuffer";
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", chromiumFlags);
    }

    // Documents and settings share a name, so the profile under
    // ~/.local/share/oriel and the launcher entry under /usr/share agree.
    QCoreApplication::setApplicationName("oriel");
    QCoreApplication::setOrganizationName("oriel");

    QApplication app(argc, argv);
    app.setApplicationVersion("0.1.0");

    // Matches the window to oriel.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("oriel");
    app.setWindowIcon(QIcon::fromTheme("oriel", QIcon(":/oriel.svg")));

    QQuickStyle::setStyle("Material");

    // Closing the window hides Oriel, so the page, login, and socket stay warm
    // for the next launch; quitting is an explicit action.
    app.setQuitOnLastWindowClosed(false);

    const QStringList arguments = app.arguments();
    const auto hasArgument = [&arguments](const QString &flag) {
        return arguments.contains(flag);
    };
    const bool background = !looking && hasArgument(QStringLiteral("--background"));
    const bool hide = !looking && hasArgument(QStringLiteral("--hide"));
    const bool toggle = !looking && hasArgument(QStringLiteral("--toggle"));
    const bool compose = !looking && hasArgument(QStringLiteral("--compose"));

    // A link from the desktop or a terminal: whatsapp://send?phone=…,
    // wa.me/…, or an api.whatsapp.com page. Normalize it here so the process
    // that owns the window and one that forwards to it open the same page.
    // Arguments start at 1: argv[0] is our own path, never a link.
    QUrl launchUrl;
    for (int i = 1; i < arguments.size(); ++i) {
        const QUrl url = Backend::webWhatsAppUrl(arguments.at(i));
        if (url.isValid()) {
            launchUrl = url;
            break;
        }
    }

    QString request;
    if (launchUrl.isValid())
        request = QStringLiteral("open ") + launchUrl.toString(QUrl::FullyEncoded);
    else if (toggle)
        request = QStringLiteral("toggle");
    else if (hide)
        request = QStringLiteral("hide");
    else if (compose)
        request = QStringLiteral("compose");
    else if (!background)
        request = QStringLiteral("show");
    SingleInstance instance;
    if (!looking && !instance.acquire(request))
        return 0;

    // One-time rename import: Oriel takes over Relay's linked session and
    // settings. The old names are literal because they are the files being
    // imported; nothing new is written under them.
    if (!looking) {
        importLegacyRelayData(
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/relay",
            Backend::profilePath(),
            QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/relay/relay.conf",
            Backend::settingsPath());
    }

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    // Outlives the engine it is handed to, and only the app has WebEngine.
    NotificationIcons notificationIcons;
    ScreenShare screenShare;

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("notificationIcons", &notificationIcons);
    engine.rootContext()->setContextProperty("screenShare", &screenShare);

    // WebEngine does not create the profile's directories itself when a
    // profile names them, and a profile without a working store cannot keep
    // WhatsApp's login from one launch to the next.
    QDir().mkpath(backend.profileFolder() + "/storage");
    QDir().mkpath(backend.profileFolder() + "/cache");
    engine.setInitialProperties({{QStringLiteral("startHidden"), background || hide}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // The launcher and tray both bring the existing window forward. Opening
    // Oriel also means its toasts have been seen, so none are left behind.
    const auto showWindow = [&engine, &backend] {
        backend.clearNotifications();
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            window->show();
            window->requestActivate();
            window->raise();
        }
    };
    QObject::connect(&instance, &SingleInstance::showRequested, &app, showWindow);
    // A status toast (link the phone, connection failing) asks for the window
    // through the backend rather than the single-instance socket.
    QObject::connect(&backend, &Backend::showRequested, &app, showWindow);

    // A second launch can ask the waiting window to go away, or to put the
    // cursor in the open chat's message box.
    const auto hideWindow = [&engine] {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
            window->hide();
    };
    const auto focusComposer = [&engine] {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
            QMetaObject::invokeMethod(window, "focusComposer");
    };
    QObject::connect(&instance, &SingleInstance::hideRequested, &app, hideWindow);
    QObject::connect(&instance, &SingleInstance::toggleRequested, &app,
                     [&engine, showWindow, hideWindow] {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        // A window the user is looking at hides; one that is visible but
        // behind another comes forward.
        if (window && window->isVisible() && window->isActive())
            hideWindow();
        else
            showWindow();
    });
    QObject::connect(&instance, &SingleInstance::composeRequested, &app,
                     [showWindow, focusComposer] {
        showWindow();
        focusComposer();
    });

    // A link reaches the page through the window's own QML function, whether
    // this process owns the window or another launch forwarded the link.
    const auto openUrl = [&engine] (const QUrl &url) {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
            QMetaObject::invokeMethod(window, "openWhatsAppUrl",
                                      Q_ARG(QVariant, QVariant::fromValue(url)));
    };
    QObject::connect(&instance, &SingleInstance::openRequested, &app,
                     [showWindow, openUrl](const QUrl &url) {
        showWindow();
        openUrl(url);
    });
    // The launch that owns the window may itself have carried a link.
    if (!looking && launchUrl.isValid()) {
        showWindow();
        openUrl(launchUrl);
    }
    // A first `--compose` has no running window to talk to yet.
    if (!looking && compose) {
        showWindow();
        focusComposer();
    }

    QMenu trayMenu;
    QSystemTrayIcon tray(app.windowIcon());
    if (!looking) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
        auto *openAction = trayMenu.addAction(QString(), &app, showWindow);
        auto *reloadAction = trayMenu.addAction(QString(), &app, [&backend] { backend.requestReload(); });
        trayMenu.addSeparator();
        auto *muteAction = trayMenu.addAction(QString());
        muteAction->setCheckable(true);
        QObject::connect(muteAction, &QAction::triggered, &backend, &Backend::toggleMute);
        auto *unmuteAction = trayMenu.addAction(QString());
        unmuteAction->setEnabled(false);
        QObject::connect(unmuteAction, &QAction::triggered, &backend, &Backend::unmuteConversations);
        trayMenu.addSeparator();
        auto *quitAction = trayMenu.addAction(QString(), &app, [] { QCoreApplication::exit(0); });

        // One update for everything the tray says: the tooltip follows the
        // unread count in the window title, and the mute entry follows the
        // backend. The icon itself is left alone; the bar draws it as-is.
        const auto updateTray = [&tray, &backend, window, muteAction] {
            const int unread = window ? Backend::unreadCount(window->title()) : 0;
            QString tooltip = QObject::tr("Oriel");
            if (unread > 0)
                tooltip = QObject::tr("Oriel — %1 unread").arg(unread);
            if (backend.muted())
                tooltip += QStringLiteral(" ") + QObject::tr("(muted)");
            tray.setToolTip(tooltip);

            muteAction->setChecked(backend.muted());
            muteAction->setText(backend.muted()
                                    ? QObject::tr("Unmute")
                                    : QObject::tr("Mute for 1 hour"));
        };

        const auto translateTray = [openAction, reloadAction, unmuteAction, quitAction] {
            openAction->setText(QObject::tr("Open"));
            reloadAction->setText(QObject::tr("Reload"));
            unmuteAction->setText(QObject::tr("Unmute conversations"));
            quitAction->setText(QObject::tr("Quit"));
        };
        translateTray();
        QObject::connect(&translator, &Translator::changed, &trayMenu, translateTray);
        QObject::connect(&translator, &Translator::changed, &app, updateTray);
        QObject::connect(&backend, &Backend::mutedChanged, &app, updateTray);
        if (window)
            QObject::connect(window, &QWindow::windowTitleChanged, &app, updateTray);
        QObject::connect(&trayMenu, &QMenu::aboutToShow, &app, [&backend, unmuteAction] {
            unmuteAction->setEnabled(backend.hasMutedConversations());
        });
        QObject::connect(&tray, &QSystemTrayIcon::activated, &app,
                         [showWindow](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger)
                showWindow();
        });
        updateTray();
        tray.setContextMenu(&trayMenu);
        tray.show();
    }

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
