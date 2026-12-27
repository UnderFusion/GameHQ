#pragma once
#include <QString>

// Thumbnail generation + cache (gamehq-data/thumbnails/<md5>.jpg).
// Images are decoded with QImageReader; video thumbnails use the existing
// Media Foundation first-frame decoder on a short-lived MTA worker thread.
namespace ThumbnailService
{
    // Rejects missing, empty and undecodable cached thumbnails.
    bool isUsableThumbnail(const QString& thumbnailPath);

    // Usable and, for screenshots, not older than the image it previews. The
    // cache is keyed by path, so a replaced screenshot needs a fresh preview.
    bool isCurrentThumbnail(const QString& thumbnailPath, const QString& filePath,
                            const QString& type);

    QString cachePath(const QString& filePath, const QString& thumbnailsDir);

    // Returns cached/created thumbnail path, or "" if not producible.
    QString ensureThumbnail(const QString& filePath, const QString& type,
                            const QString& thumbnailsDir);
}
