#pragma once

#include <QString>

namespace PathScope
{
// True for the folder itself and everything below it. Both paths are clean and
// use '/'; a drive root ("D:/") already ends with one.
inline bool contains(const QString& folder, const QString& path)
{
    if (path.compare(folder, Qt::CaseInsensitive) == 0)
        return true;
    return path.startsWith(folder.endsWith(QLatin1Char('/')) ? folder : folder + QLatin1Char('/'),
                           Qt::CaseInsensitive);
}
}
