#include "storage/ThumbnailService.h"
#include "capture/ReplayExporter.h"
#include "core/AtomicImageFile.h"
#include "core/ThumbnailCachePath.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QDir>
#include <QThreadPool>
#include <QSemaphore>

#ifdef Q_OS_WIN
#include <objbase.h>
#endif

namespace ThumbnailService
{

bool isUsableThumbnail(const QString& thumbnailPath)
{
    const QFileInfo info(thumbnailPath);
    if (!info.isFile() || info.size() <= 0)
        return false;

    QImageReader reader(thumbnailPath);
    reader.setDecideFormatFromContent(true);
    return reader.canRead();
}

bool isCurrentThumbnail(const QString& thumbnailPath, const QString& filePath,
                        const QString& type)
{
    if (!isUsableThumbnail(thumbnailPath))
        return false;
    Q_UNUSED(type)
    const QFileInfo source(filePath);
    return !source.exists()
        || QFileInfo(thumbnailPath).lastModified() >= source.lastModified();
}

QString cachePath(const QString& filePath, const QString& thumbnailsDir)
{
    return ThumbnailCachePath::forSource(filePath, thumbnailsDir);
}

QString ensureThumbnail(const QString& filePath, const QString& type,
                        const QString& thumbnailsDir)
{
    const QString thumbPath = cachePath(filePath, thumbnailsDir);
    if (isCurrentThumbnail(thumbPath, filePath, type))
        return thumbPath;
    if (QFileInfo::exists(thumbPath))
        QFile::remove(thumbPath);

    QDir().mkpath(thumbnailsDir);
    if (type == QLatin1String("video")) {
        bool saved = false;
        // Media Foundation requires an MTA. Reuse a dedicated pool instead
        // of creating and joining a Windows thread for every video.
        static QThreadPool decoders;
        static const bool configured = [] { decoders.setMaxThreadCount(2); decoders.setObjectName(QStringLiteral("GameHQ video decode")); return true; }();
        Q_UNUSED(configured)
        QSemaphore done;
        decoders.start([&] {
#ifdef Q_OS_WIN
            const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
            QImage frame;
            saved = ReplayExporter::grabThumbnail(filePath, frame)
                    && !frame.isNull() && AtomicImageFile::write(frame, thumbPath, "JPG", 85);
#ifdef Q_OS_WIN
            if (SUCCEEDED(initialized))
                CoUninitialize();
#endif
            done.release();
        });
        done.acquire();
        return saved ? thumbPath : QString();
    }
    if (type != QLatin1String("screenshot"))
        return {};

    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    // Decode downscaled to keep the scan pass fast on 4K screenshots.
    const QSize original = reader.size();
    if (!original.isEmpty() && (original.width() > 512 || original.height() > 512)) {
        auto scaled = original.scaled(512, 512, Qt::KeepAspectRatio);
        reader.setScaledSize(scaled.expandedTo(QSize(1, 1)));
    }

    const QImage image = reader.read();
    if (image.isNull())
        return {};
    if (!AtomicImageFile::write(image, thumbPath, "JPG", 85))
        return {};
    return thumbPath;
}

} // namespace ThumbnailService
