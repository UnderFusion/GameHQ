#pragma once

#include <QCryptographicHash>
#include <QString>

namespace ThumbnailCachePath
{
inline QString forSource(const QString& path, const QString& directory)
{
    const QString key = QString::fromLatin1(
        QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Md5).toHex());
    return directory + QLatin1Char('/') + key + QLatin1String(".jpg");
}
}
