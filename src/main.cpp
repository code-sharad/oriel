// Relay — WhatsApp Web in a native Omarchy window.

#include <QtWebEngineQuick/QtWebEngineQuick>

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QUrl>

#include "app/notificationicons.h"
#include "backend.h"
#include "singleinstance.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // Documents and settings share a name, so the profile under
    // ~/.local/share/relay and the launcher entry under /usr/share agree.
    QCoreApplication::setApplicationName("relay");
    QCoreApplication::setOrganizationName("relay");

    QApplication app(argc, argv);
    app.setApplicationVersion("0.1.0");

    // Matches the window to relay.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("relay");
    app.setWindowIcon(QIcon::fromTheme("relay", QIcon(":/relay.svg")));

    QQuickStyle::setStyle("Material");

    // Closing the window hides Relay, so the page, login, and socket stay warm
    // for the next launch; quitting is an explicit action.
    app.setQuitOnLastWindowClosed(false);

    // A look run is a separate, short-lived process: it must draw its own
    // window even while the user's Relay is still running in the background.
    const bool looking = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");
    const bool background = !looking && app.arguments().contains(QStringLiteral("--background"));
    SingleInstance instance;
    if (!looking && !instance.acquire(!background))
        return 0;

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    // Outlives the engine it is handed to, and only the app has WebEngine.
    NotificationIcons notificationIcons;

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("notificationIcons", &notificationIcons);

    // WebEngine does not create the profile's directories itself when a
    // profile names them, and a profile without a working store cannot keep
    // WhatsApp's login from one launch to the next.
    QDir().mkpath(backend.profileFolder() + "/storage");
    QDir().mkpath(backend.profileFolder() + "/cache");
    engine.setInitialProperties({{QStringLiteral("startHidden"), background}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // The launcher and tray both bring the existing window forward.
    const auto showWindow = [&engine] {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            window->show();
            window->requestActivate();
            window->raise();
        }
    };
    QObject::connect(&instance, &SingleInstance::showRequested, &app, showWindow);

    QMenu trayMenu;
    QSystemTrayIcon tray(app.windowIcon());
    if (!looking) {
        auto *openAction = trayMenu.addAction(QString(), &app, showWindow);
        auto *quitAction = trayMenu.addAction(QString(), &app, [] { QCoreApplication::exit(0); });
        const auto translateTray = [openAction, quitAction] {
            openAction->setText(QCoreApplication::translate("Tray", "Open"));
            quitAction->setText(QCoreApplication::translate("Tray", "Quit"));
        };
        translateTray();
        QObject::connect(&translator, &Translator::changed, &trayMenu, translateTray);
        QObject::connect(&tray, &QSystemTrayIcon::activated, &app,
                         [showWindow](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger)
                showWindow();
        });
        tray.setToolTip(QStringLiteral("Relay"));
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
