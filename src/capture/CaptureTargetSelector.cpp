#include "capture/CaptureTargetSelector.h"

#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"

bool CaptureTargetSelector::backgroundEnabled() const
{
    return m_config && m_config->value(ConfigKeys::CaptureBackground, false).toBool();
}

bool CaptureTargetSelector::retains(const ForegroundGame& game) const
{
    return game.processStarted && GameDetector::canRetainCaptureTarget(game, m_config);
}

ForegroundGame CaptureTargetSelector::select(const ForegroundGame& foreground)
{
    const bool foregroundEligible = !foreground.isPlaynitePauseMenu
        && GameDetector::shouldCapture(foreground, m_config)
        && GameDetector::windowMatchesProcess(foreground.hwnd, foreground.pid, foreground.processStarted);
    if (foregroundEligible && !foreground.viaShellFallback && retains(foreground)) {
        m_lastFocused = foreground;
        m_recent.removeIf([&](const ForegroundGame& recent) { return recent.hwnd == foreground.hwnd; });
        m_recent.prepend(foreground);
        if (m_recent.size() > 8)
            m_recent.removeLast();
    }
    if (m_pinned.valid && !retains(m_pinned))
        m_pinned = {};
    if (m_pinned.valid)
        return m_pinned;
    if (backgroundEnabled()) {
        if (!retains(m_lastFocused))
            m_lastFocused = {};
        // Keep the last game; with none to keep, capture what may be captured
        // in front, as without background capture (#37: Always mode).
        if (m_lastFocused.valid)
            return m_lastFocused;
    }
    return foregroundEligible ? foreground : ForegroundGame{};
}

QList<ForegroundGame> CaptureTargetSelector::recent()
{
    m_recent.removeIf([this](const ForegroundGame& game) {
        return !GameDetector::shouldCapture(game, m_config)
            || !GameDetector::windowMatchesProcess(game.hwnd, game.pid, game.processStarted);
    });
    return m_recent;
}

bool CaptureTargetSelector::pin(const ForegroundGame& target)
{
    if (!retains(target))
        return false;
    m_pinned = target;
    return true;
}

void CaptureTargetSelector::clear()
{
    m_recent.clear();
    m_lastFocused = {};
    m_pinned = {};
}
