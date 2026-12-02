#pragma once

// aud3-b2: the shipped locale list has one source of truth, i18n/locales.json.
// Tests derive "how many production languages" from it instead of pinning a
// number that every new locale breaks. Read straight from the JSON, not through
// LocaleRegistry, so the registry is still checked against the raw manifest.
#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace TestLocaleManifest {

// Tags of the production locales (state "enabled"), in manifest order. Empty
// when the manifest cannot be parsed, so a caller's non-empty check fails loudly.
inline QStringList enabledTags(const QByteArray& manifestJson)
{
    QStringList tags;
    const QJsonDocument document = QJsonDocument::fromJson(manifestJson);
    for (const QJsonValue& value : document.object().value(QStringLiteral("locales")).toArray()) {
        const QJsonObject locale = value.toObject();
        if (locale.value(QStringLiteral("state")).toString() == QLatin1String("enabled"))
            tags.append(locale.value(QStringLiteral("tag")).toString());
    }
    return tags;
}

inline QStringList enabledTagsFromFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return enabledTags(file.readAll());
}

inline QStringList sorted(QStringList list)
{
    list.sort();
    return list;
}

} // namespace TestLocaleManifest
