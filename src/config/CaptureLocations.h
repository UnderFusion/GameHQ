#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

class ConfigManager;

class CaptureLocations : public QObject
{
    Q_OBJECT
public:
    enum class Kind { Screenshots, Clips };

    explicit CaptureLocations(ConfigManager* config, QObject* parent = nullptr);

    QString screenshotsBaseRoot() const;
    QString clipsBaseRoot() const;
    QString screenshotDir(const QString& gameName) const;
    QString clipsDir(const QString& gameName) const;
    QStringList managedRoots() const;
    // Whether captures can be written below `root`: the folder itself, or the
    // nearest existing one it would be created in, is there and writable. Reads
    // only, but can wait for a sleeping or disconnected drive.
    static bool isUsable(const QString& root);

    bool setBaseRoot(Kind kind, const QString& path, QString* error = nullptr);
    bool resetBaseRoot(Kind kind, QString* error = nullptr);
    void preserveCurrentRoots();

signals:
    void locationsChanged();

private:
    QString configuredRoot(const QString& key) const;
    QString keyFor(Kind kind) const;
    void rememberPreviousRoot(const QString& root);

    ConfigManager* m_config;
};
