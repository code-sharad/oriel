// Relay — WhatsApp Web in a native Omarchy window.

#include <QtWebEngineQuick/QtWebEngineQuick>

#include <QApplication>
#include <QAction>
#include <QColor>
#include <QDir>
#include <QFont>
#include <QIcon>
#include <QKeySequence>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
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

namespace {

// The tray icon with its unread count on a corner badge, drawn in the theme's
// accent so a theme change recolours it like everything else. "99+" keeps a
// four-digit count from shrinking the number past legibility.
QIcon trayIcon(const QIcon &base, int unread, const QColor &accent, const QColor &onAccent) {
    if (unread <= 0)
        return base;

    constexpr int kEdge = 64;
    constexpr int kBadge = 30;
    QPixmap canvas(kEdge, kEdge);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QPixmap icon = base.pixmap(kEdge, kEdge);
    if (!icon.isNull())
        painter.drawPixmap((kEdge - icon.width()) / 2, (kEdge - icon.height()) / 2, icon);

    const QRect badge(kEdge - kBadge, 0, kBadge, kBadge);
    painter.setPen(Qt::NoPen);
    painter.setBrush(accent);
    painter.drawEllipse(badge);

    const bool many = unread > 99;
    QFont font = painter.font();
    font.setBold(true);
    font.setPixelSize(many ? 13 : 18);
    painter.setFont(font);
    painter.setPen(onAccent);
    painter.drawText(badge, Qt::AlignCenter, many ? QStringLiteral("99+") : QString::number(unread));
    return QIcon(canvas);
}

} // namespace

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

    // The launcher and tray both bring the existing window forward. Opening
    // Relay also means its toasts have been seen, so none are left behind.
    const auto showWindow = [&engine, &backend] {
        backend.clearNotifications();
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

        const QIcon baseIcon = app.windowIcon();
        // One update for everything the tray says: the badge and tooltip
        // follow the unread count in the window title, and the mute entry
        // follows the backend.
        const auto updateTray = [&tray, &backend, &theme, window, baseIcon, muteAction] {
            const int unread = window ? Backend::unreadCount(window->title()) : 0;
            tray.setIcon(trayIcon(baseIcon, unread, theme.accent(), theme.accentForeground()));

            QString tooltip = QCoreApplication::translate("Tray", "Relay");
            if (unread > 0)
                tooltip = QCoreApplication::translate("Tray", "Relay — %1 unread").arg(unread);
            if (backend.muted())
                tooltip += QCoreApplication::translate("Tray", " (muted)");
            tray.setToolTip(tooltip);

            muteAction->setChecked(backend.muted());
            muteAction->setText(backend.muted()
                                    ? QCoreApplication::translate("Tray", "Unmute")
                                    : QCoreApplication::translate("Tray", "Mute for 1 hour"));
        };

        const auto translateTray = [openAction, reloadAction, unmuteAction, quitAction] {
            openAction->setText(QCoreApplication::translate("Tray", "Open"));
            reloadAction->setText(QCoreApplication::translate("Tray", "Reload"));
            unmuteAction->setText(QCoreApplication::translate("Tray", "Unmute conversations"));
            quitAction->setText(QCoreApplication::translate("Tray", "Quit"));
        };
        translateTray();
        QObject::connect(&translator, &Translator::changed, &trayMenu, translateTray);
        QObject::connect(&translator, &Translator::changed, &app, updateTray);
        QObject::connect(&theme, &Theme::changed, &app, updateTray);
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
