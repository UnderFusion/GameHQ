#pragma once

#include <QImage>
#include <QImageWriter>
#include <QSaveFile>

namespace AtomicImageFile
{
// An interrupted write must not replace a valid image with a partial file.
inline bool write(const QImage& image, const QString& path,
                  const QByteArray& format, int quality = -1)
{
    if (image.isNull() || path.isEmpty())
        return false;

    QSaveFile output(path);
    output.setDirectWriteFallback(false);
    if (!output.open(QIODevice::WriteOnly))
        return false;

    bool written = false;
    {
        QImageWriter writer(&output, format);
        if (quality >= 0)
            writer.setQuality(quality);
        written = writer.write(image);
    }
    if (!written) {
        output.cancelWriting();
        return false;
    }
    return output.commit();
}
}
