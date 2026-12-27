#pragma once

#include <QDateTime>
#include <QString>

namespace MappingPresetStorageDetail
{
inline QString mappingNow()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}
} // namespace MappingPresetStorageDetail
