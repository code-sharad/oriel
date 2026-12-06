// Relay — WhatsApp Web in a native Omarchy window.

#include <QtWebEngineQuick/QtWebEngineQuick>

#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "singleinstance.h"
#include "theme.h"
#include "translator.h"

int main(int argc, char *argv[]) {
    // Documents and settings share a name, so the profile under
    // ~/.local/share/relay and the launcher entry under /usr/share agree.
    QCoreApplication::setApplicationName("relay");
    QCoreApplication::setOrganizationName("relay");

    QGuiApplication app(argc, argv);
    app.setApplicationVersion("0.1.0");

    // Matches the window to relay.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("relay");
    app.setWindowIcon(QIcon::fromTheme("relay", QIcon(":/relay.svg")));

    QQuickStyle::setStyle("Material");

    // Closing the window hides Relay, so the page, login, and socket stay warm
    // for the next launch; Ctrl+Q is what quits.
    app.setQuitOnLastWindowClosed(false);

    // A look run is a separate, short-lived process: it must draw its own
    // window even while the user's Relay is still running in the background.
    const bool looking = qEnvironmentVariableIsSet("OMARCHY_LOOK_SCREENSHOT");
    SingleInstance instance;
    if (!looking && !instance.acquire())
        return 0;

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);

    // WebEngine does not create the profile's directories itself when a
    // profile names them, and a profile without a working store cannot keep
    // WhatsApp's login from one launch to the next.
    QDir().mkpath(backend.profileFolder() + "/storage");
    QDir().mkpath(backend.profileFolder() + "/cache");
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // A second launch from the launcher, or a click on a notification, brings
    // the one window forward instead of starting another Chromium.
    QObject::connect(&instance, &SingleInstance::showRequested, &app, [&engine] {
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            window->show();
            window->requestActivate();
            window->raise();
        }
    });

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
