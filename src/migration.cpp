#include "migration.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace {

void copyTree(const QString &from, const QString &to) {
    const QDir source(from);
    if (!source.exists())
        return;
    QDir().mkpath(to);
    const QDir target(to);
    for (const QFileInfo &entry : source.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString destination = target.filePath(entry.fileName());
        if (entry.isDir()) {
            copyTree(entry.filePath(), destination);
        } else if (!QFileInfo::exists(destination)) {
            QFile::copy(entry.filePath(), destination);
        }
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
        QFile::copy(legacySettings, settings);
    }
}
