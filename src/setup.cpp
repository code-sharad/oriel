#include "setup.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>

namespace {
const QString kAutostartLine = QStringLiteral("o.launch_on_start(\"relay --background\")");
} // namespace

bool hasRelayAutostart(const QString &contents) {
    static const QRegularExpression line(R"(^\s*o\.launch_on_start\(\s*["']relay\b)");
    for (const QString &text : contents.split('\n', Qt::SkipEmptyParts))
        if (line.match(text).hasMatch())
            return true;
    return false;
}

int runRelaySetup() {
    QTextStream out(stdout);
    bool ok = true;

    // The desktop finds the entry under the user's applications directory;
    // xdg-mime records the choice in mimeapps.list.
    const int mime = QProcess::execute(
        QStringLiteral("xdg-mime"),
        {QStringLiteral("default"), QStringLiteral("relay.desktop"),
         QStringLiteral("x-scheme-handler/whatsapp")});
    if (mime == 0) {
        out << "Relay is the whatsapp:// handler now.\n";
    } else {
        ok = false;
        out << "Could not register the whatsapp:// handler. Install Relay first "
               "(cmake --install build --prefix ~/.local).\n";
    }
    QProcess::execute(QStringLiteral("update-desktop-database"),
                      {QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation)});

    const QString folder = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
                           + QStringLiteral("/hypr");
    const QString path = folder + QStringLiteral("/autostart.lua");
    QFile file(path);
    QString contents;
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) {
            ok = false;
            out << "Could not read " << path << ".\n";
            out.flush();
            return 1;
        }
        contents = QString::fromUtf8(file.readAll());
        file.close();
    }

    if (hasRelayAutostart(contents)) {
        out << "Autostart is already set in " << path << ".\n";
    } else if (!QDir().mkpath(folder) || !file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        ok = false;
        out << "Could not write " << path << ".\n";
    } else {
        QByteArray addition;
        if (!contents.isEmpty() && !contents.endsWith('\n'))
            addition += '\n';
        addition += '\n' + kAutostartLine.toUtf8() + '\n';
        file.write(addition);
        file.close();
        out << "Added Relay's background start to " << path << ".\n";
    }

    out << "Optional keybindings for ~/.config/hypr/bindings.lua:\n"
           "  o.bind(\"SUPER + SHIFT + W\", \"Relay\", \"relay --toggle\")\n"
           "  o.bind(\"SUPER + SHIFT + M\", \"Message in Relay\", \"relay --compose\")\n";
    out.flush();
    return ok ? 0 : 1;
}
