#include "storage/ThumbnailService.h"
#include "capture/ReplayExporter.h"
#include "core/AtomicImageFile.h"
#include "core/ThumbnailCachePath.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QDir>
#include <QThread>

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
    if (type != QLatin1String("screenshot"))
        return true;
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
        QThread* worker = QThread::create([&] {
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
        });
        worker->start();
        worker->wait();
        delete worker;
        return saved ? thumbPath : QString();
    }
    if (type != QLatin1String("screenshot"))
        return {};

    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    // Decode downscaled to keep the scan pass fast on 4K screenshots.
    const QSize original = reader.size();
    if (original.isValid() && original.width() > 512)
        reader.setScaledSize(QSize(512, qMax(1, original.height() * 512 / original.width())));

    const QImage image = reader.read();
    if (image.isNull())
        return {};
    if (!AtomicImageFile::write(image, thumbPath, "JPG", 85))
        return {};
    return thumbPath;
}

} // namespace ThumbnailService
