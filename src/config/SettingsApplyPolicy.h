#pragma once

#include <QString>
#include <QStringList>

// Classifies live settings, replay rebuilds and application restart settings.
// Unknown forward-compatible keys are live by default. A unit test keeps
// every built-in key explicit.
class SettingsApplyPolicy
{
public:
    enum class Action {
        ApplyLive,
        RestartReplayBuffer,
        RestartApplication,
    };

    static Action actionFor(const QString& key);
    static bool requiresReplayBufferRestart(const QString& key);
    static bool requiresReplayBufferRestart(const QStringList& keys);
    static QStringList classifiedKeys();
};
