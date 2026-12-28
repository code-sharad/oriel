#include "setup.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

#ifdef Q_OS_UNIX
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {
const QString kAutostartLine = QStringLiteral("o.launch_on_start(\"oriel --background\")");
// The line 0.1.0 wrote, before the rename. Upgrading replaces it so the
// session does not try to launch a binary that no longer exists.
const QRegularExpression kLegacyAutostart(
    R"(^(\s*)o\.launch_on_start\(\s*["']relay(?:\s|["'])[^\n]*$)");

// The name after the quote has to be the whole command or a word: a command
// such as "oriel-other" is not Oriel.
const QRegularExpression kOrielAutostart(
    R"(^\s*o\.launch_on_start\(\s*["']oriel(?:\s|["']))");

// Lua comments can hide a launch line, both line comments and long comments
// such as --[[ ... ]] or --[=[ ... ]=]. Return the line with comments blanked
// out, preserving columns, while carrying an open long comment across lines.
QString codeWithoutComments(const QString &line, bool &inBlock, QString &closer) {
    QString out;
    qsizetype index = 0;
    if (inBlock) {
        const qsizetype end = line.indexOf(closer);
        if (end < 0)
            return {};
        index = end + closer.size();
        out = QString(index, QLatin1Char(' '));
        inBlock = false;
    }
    while (index < line.size()) {
        const QChar c = line.at(index);
        if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
            out += c;
            ++index;
            while (index < line.size()) {
                const QChar inside = line.at(index);
                out += inside;
                if (inside == QLatin1Char('\\') && index + 1 < line.size()) {
                    out += line.at(index + 1);
                    index += 2;
                    continue;
                }
                ++index;
                if (inside == c)
                    break;
            }
            continue;
        }
        if (c == QLatin1Char('-') && index + 1 < line.size() && line.at(index + 1) == QLatin1Char('-')) {
            qsizetype opener = index + 2;
            if (opener < line.size() && line.at(opener) == QLatin1Char('[')) {
                ++opener;
                int equals = 0;
                while (opener < line.size() && line.at(opener) == QLatin1Char('=')) {
                    ++equals;
                    ++opener;
                }
                if (opener < line.size() && line.at(opener) == QLatin1Char('[')) {
                    const QString endToken =
                        QStringLiteral("]") + QString(equals, QLatin1Char('=')) + QStringLiteral("]");
                    const qsizetype end = line.indexOf(endToken, opener + 1);
                    if (end < 0) {
                        closer = endToken;
                        inBlock = true;
                        return out;
                    }
                    const qsizetype next = end + endToken.size();
                    out += QString(next - index, QLatin1Char(' '));
                    index = next;
                    continue;
                }
            }
            // A line comment hides the rest of the line.
            break;
        }
        out += c;
        ++index;
    }
    return out;
}
} // namespace

bool hasOrielAutostart(const QString &contents) {
    bool inBlock = false;
    QString closer;
    for (const QString &line : contents.split('\n', Qt::SkipEmptyParts)) {
        const QString code = codeWithoutComments(line, inBlock, closer);
        if (kOrielAutostart.match(code).hasMatch())
            return true;
    }
    return false;
}

QString mergeOrielAutostart(const QString &contents) {
    if (hasOrielAutostart(contents))
        return contents;

    QString result;
    bool replacedLegacy = false;
    bool inBlock = false;
    QString closer;
    qsizetype position = 0;
    while (position < contents.size()) {
        const qsizetype newline = contents.indexOf('\n', position);
        const qsizetype end = newline >= 0 ? newline : contents.size();
        QString line = contents.mid(position, end - position);
        const qsizetype next = newline >= 0 ? newline + 1 : contents.size();
        position = next;

        QString ending;
        if (line.endsWith('\r')) {
            line.chop(1);
            ending = QStringLiteral("\r\n");
        } else if (newline >= 0) {
            ending = QStringLiteral("\n");
        }

        if (inBlock) {
            if (line.contains(closer))
                inBlock = false;
            result += line + ending;
            continue;
        }
        bool inBlockAfterScan = inBlock;
        QString scanCloser = closer;
        const QString code = codeWithoutComments(line, inBlockAfterScan, scanCloser);
        if (inBlockAfterScan) {
            // The line opens a long comment that does not close on this line.
            inBlock = inBlockAfterScan;
            closer = scanCloser;
            result += line + ending;
            continue;
        }
        const QRegularExpressionMatch legacy = kLegacyAutostart.match(code);
        if (legacy.hasMatch()) {
            if (!replacedLegacy) {
                result += legacy.captured(1) + kAutostartLine + ending;
                replacedLegacy = true;
            }
            // A second old line would start a duplicate: drop it.
            continue;
        }
        result += line + ending;
    }

    if (replacedLegacy)
        return result;

    // No old line to replace: append ours, keeping the existing trailing
    // newline style and leaving a blank line before the new entry.
    QString updated = contents;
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
    } else if (!QDir().mkpath(folder)) {
        ok = false;
        out << "Could not write " << path << ".\n";
    } else {
        // Save atomically so a directory that cannot hold a temp file fails
        // the write instead of truncating the user's autostart first. Follow a
        // user's dotfiles symlink rather than replacing it with a new file.
        const QFileInfo pathInfo(path);
        QString savePath = path;
        if (pathInfo.isSymLink()) {
            const QString canonical = pathInfo.canonicalFilePath();
            const QString target = pathInfo.symLinkTarget();
            if (!canonical.isEmpty())
                savePath = canonical;
            else if (!target.isEmpty())
                savePath = QDir::isRelativePath(target) ? QDir(pathInfo.absolutePath()).filePath(target) : target;
        }
        const QFileInfo existing(savePath);
        const bool hadGroup = existing.exists();
        const uint groupId = existing.groupId();
        QSaveFile save(savePath);
        save.setDirectWriteFallback(false);
        const QByteArray bytes = updated.toUtf8();
        if (!save.open(QIODevice::WriteOnly) || save.write(bytes) != bytes.size()
            || !save.commit()) {
            ok = false;
            out << "Could not write " << path << ".\n";
        } else {
#ifdef Q_OS_UNIX
            // QSaveFile keeps the mode but creates the temp file in the
            // process's own group; put a group-shared file back in its group.
            if (hadGroup) {
                const QByteArray encoded = QFile::encodeName(savePath);
                ::chown(encoded.constData(), static_cast<uid_t>(-1), static_cast<gid_t>(groupId));
            }
#else
            Q_UNUSED(hadGroup)
            Q_UNUSED(groupId)
#endif
            out << "Set Oriel's background start in " << path << ".\n";
        }
    }

    out << "Optional keybindings for ~/.config/hypr/bindings.lua:\n"
           "  o.bind(\"SUPER + SHIFT + W\", \"Oriel\", \"oriel --toggle\")\n"
           "  o.bind(\"SUPER + SHIFT + M\", \"Message in Oriel\", \"oriel --compose\")\n";
    out.flush();
    return ok ? 0 : 1;
}
