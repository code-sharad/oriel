#include "notificationicons.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QStandardPaths>
#include <QWebEngineNotification>

namespace {
// The desktops' toast draws this at its own size; 96 px keeps avatars sharp
// on a HiDPI screen without keeping a full-size image around.
constexpr int kEdge = 96;
} // namespace

NotificationIcons::NotificationIcons(QObject *parent) : QObject(parent) {
    QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (base.isEmpty())
        base = QDir::tempPath() + "/oriel-cache";
    m_folder = base + "/notifications";
    QDir folder(m_folder);
    folder.mkpath(".");
    // Contact pictures are private; keep the cache directory to the user.
    QFile::setPermissions(m_folder, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    // Icons only need to live while a toast is up, and each launch meets
    // WhatsApp afresh, so nothing from the last session is worth keeping.
    for (const QString &file : folder.entryList({QStringLiteral("*.png")}, QDir::Files))
        folder.remove(file);
}

QString NotificationIcons::save(QObject *object) {
    auto *notification = qobject_cast<QWebEngineNotification *>(object);
    if (!notification)
        return {};
    const QImage icon = notification->icon();
    if (icon.isNull())
        return {};

    // A notification icon may be any shape; the toast wants a square, so fit
    // it whole on a transparent canvas rather than cropping a logo's edges.
    QImage square(kEdge, kEdge, QImage::Format_ARGB32_Premultiplied);
    square.fill(Qt::transparent);
    const QImage scaled = icon.scaled(kEdge, kEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&square);
    painter.drawImage((kEdge - scaled.width()) / 2, (kEdge - scaled.height()) / 2, scaled);
    painter.end();

    // Hash the encoded image, not the conversation: the same sender's picture
    // is stored once however many messages arrive, and two different images
    // for one conversation never share a file.
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !square.save(&buffer, "PNG"))
        return {};
    const QString path = m_folder + "/"
        + QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha1).toHex())
        + QStringLiteral(".png");
    if (QFile::exists(path))
        return path;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return {};
    if (file.write(png) != png.size()) {
        file.close();
        QFile::remove(path);
        return {};
    }
    file.close();
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    return path;
}
