#include "setup.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>

namespace {
const QString kAutostartLine = QStringLiteral("o.launch_on_start(\"oriel --background\")");
// The line 0.1.0 wrote, before the rename. Upgrading replaces it so the
// session does not try to launch a binary that no longer exists.
const QRegularExpression kLegacyAutostart(
    R"(^(\s*)o\.launch_on_start\(\s*["']relay\b[^\n]*$)", QRegularExpression::MultilineOption);
} // namespace

bool hasOrielAutostart(const QString &contents) {
    static const QRegularExpression line(R"(^\s*o\.launch_on_start\(\s*["']oriel\b)");
    for (const QString &text : contents.split('\n', Qt::SkipEmptyParts))
        if (line.match(text).hasMatch())
            return true;
    return false;
}

QString mergeOrielAutostart(const QString &contents) {
    if (hasOrielAutostart(contents))
        return contents;

    QString updated = contents;
    const QRegularExpressionMatch legacy = kLegacyAutostart.match(updated);
    if (legacy.hasMatch()) {
        updated.replace(legacy.capturedStart(), legacy.capturedLength(),
                        legacy.captured(1) + kAutostartLine);
        return updated;
    }

    if (!updated.isEmpty() && !updated.endsWith('\n'))
        updated += '\n';
    if (!updated.isEmpty())
        updated += '\n';
    return updated + kAutostartLine + '\n';
}

int runOrielSetup() {
    QTextStream out(stdout);
    bool ok = true;

    // The desktop finds the entry under the user's applications directory;
    // xdg-mime records the choice in mimeapps.list.
    const int mime = QProcess::execute(
        QStringLiteral("xdg-mime"),
        {QStringLiteral("default"), QStringLiteral("oriel.desktop"),
         QStringLiteral("x-scheme-handler/whatsapp")});
    if (mime == 0) {
        out << "Oriel is the whatsapp:// handler now.\n";
    } else {
        ok = false;
        out << "Could not register the whatsapp:// handler. Install Oriel first "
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

    const QString updated = mergeOrielAutostart(contents);
    if (updated == contents) {
        out << "Autostart is already set in " << path << ".\n";
    } else if (!QDir().mkpath(folder) || !file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        ok = false;
        out << "Could not write " << path << ".\n";
    } else {
        file.write(updated.toUtf8());
        file.close();
        out << "Set Oriel's background start in " << path << ".\n";
    }

    out << "Optional keybindings for ~/.config/hypr/bindings.lua:\n"
           "  o.bind(\"SUPER + SHIFT + W\", \"Oriel\", \"oriel --toggle\")\n"
           "  o.bind(\"SUPER + SHIFT + M\", \"Message in Oriel\", \"oriel --compose\")\n";
    out.flush();
    return ok ? 0 : 1;
}
