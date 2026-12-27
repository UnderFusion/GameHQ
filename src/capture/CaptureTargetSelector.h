#pragma once

#include "games/GameDetector.h"

#include <QList>

class ConfigManager;

// Which window capture follows (GUI thread): a pinned one, the last game with
// background capture on, or the eligible window in front. It only chooses;
// starting and stopping the replay stays with FramePumpService.
class CaptureTargetSelector
{
public:
    explicit CaptureTargetSelector(const ConfigManager* config) : m_config(config) {}

    ForegroundGame select(const ForegroundGame& foreground);
    // Recently focused windows that may still be captured, newest first.
    QList<ForegroundGame> recent();

    bool pin(const ForegroundGame& target);
    void unpin() { m_pinned = {}; }
    bool hasPin() const { return m_pinned.valid; }
    // A pin or the game background capture keeps: these win over the window
    // in front.
    bool holdsTarget() const { return m_pinned.valid || (backgroundEnabled() && m_lastFocused.valid); }
    bool backgroundEnabled() const;
    void clear();

private:
    friend class CaptureAcknowledgementTest;
    bool retains(const ForegroundGame& game) const;

    const ConfigManager* m_config = nullptr;
    ForegroundGame m_pinned;
    ForegroundGame m_lastFocused;
    QList<ForegroundGame> m_recent;
};
