#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QRect>
#include <QString>
#include <QWindow>

class ConfigManager;

class WindowPlacementController : public QObject
{
    Q_OBJECT
public:
    explicit WindowPlacementController(ConfigManager* config, QObject* parent = nullptr);
    Q_INVOKABLE QRect restoredWindowGeometry() const;
    Q_INVOKABLE QRect repairedWindowGeometry(const QRectF& current) const;
    // 0 stable, 1 geometry changed, 2 the monitor binding is still settling.
    Q_INVOKABLE int settleWindowPlacement(QWindow* window);
    Q_INVOKABLE bool windowPlacementSettled(QWindow* window) const;

private:
    ConfigManager* const m_config;
    QString m_lastPlacementLog;
    QElapsedTimer m_displayRefreshAsked;
};
