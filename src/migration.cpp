#include "migration.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_UNIX
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

void preserveGroup(const QString &path, uint groupId) {
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(path);
    ::chown(encoded.constData(), static_cast<uid_t>(-1), static_cast<gid_t>(groupId));
#else
    Q_UNUSED(path)
    Q_UNUSED(groupId)
#endif
}

void copyTree(const QString &from, const QString &to) {
    const QDir source(from);
    if (!source.exists() || !QFileInfo(from).isReadable())
        return;
    const QFileInfo sourceInfo(from);
    const bool createdTarget = !QFileInfo::exists(to);
    if (!QDir().mkpath(to))
        return;
    const QDir target(to);
    for (const QFileInfo &entry : source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        // Never follow a link: a profile can contain Chromium's SingletonLock
        // link to the host, and a link loop must not spin through the copy.
        if (entry.isSymLink())
            continue;
        const QString destination = target.filePath(entry.fileName());
        if (entry.isDir()) {
            copyTree(entry.filePath(), destination);
        } else if (!QFileInfo::exists(destination)) {
            if (QFile::copy(entry.filePath(), destination))
                preserveGroup(destination, entry.groupId());
        }
    }
    if (createdTarget) {
        // A fresh directory takes the legacy directory's restricted mode and
        // group instead of the process umask.
        preserveGroup(to, sourceInfo.groupId());
        QFile::setPermissions(to, sourceInfo.permissions());
    }
}

} // namespace

void importLegacyRelayData(const QString &legacyProfile, const QString &profile,
                           const QString &legacySettings, const QString &settings) {
    if (legacyProfile.isEmpty() || profile.isEmpty())
        return;

    // Take the browser profile only while Oriel has not linked; a profile that
    // already holds a login must never be overwritten. Copy rather than move,
    // so Relay keeps working until the user quits it and removes the old files.
    const bool hadCookies = QFileInfo::exists(legacyProfile + "/storage/Cookies");
    const bool hasCookies = QFileInfo::exists(profile + "/storage/Cookies");
    if (hadCookies && !hasCookies) {
        copyTree(legacyProfile + "/storage", profile + "/storage");
        copyTree(legacyProfile + "/cache", profile + "/cache");
    }

    if (!legacySettings.isEmpty() && !settings.isEmpty()
            && QFileInfo::exists(legacySettings) && !QFileInfo::exists(settings)) {
        QDir().mkpath(QFileInfo(settings).absolutePath());
        if (QFile::copy(legacySettings, settings))
            preserveGroup(settings, QFileInfo(legacySettings).groupId());
    }
}
