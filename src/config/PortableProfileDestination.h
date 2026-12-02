#pragma once

#include <QString>

class QJsonObject;

// Private helpers shared by portable-profile import and its destination checks.
namespace PortableProfileDestination
{
extern const QString kReleaseTrustStateFile;
bool readConfig(const QString& path, QJsonObject& object, QString& error);
bool isQuarantinedConfig(const QString& fileName);
bool destinationIsEmpty(const QString& root, QString& error);
}
