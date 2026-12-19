#pragma once

#include <QtGlobal>

namespace FramePollPolicy {
inline constexpr qint64 freshMs = 2000;
enum class Screenshot { Wait, CachedFrame, StillSession };

constexpr Screenshot screenshot(bool pending, bool stillBusy, qint64 waitedMs,
                                bool paused, qint64 ageMs, bool cursorMatches)
{
    if (!pending)
        return Screenshot::Wait;
    if (paused || ageMs < 0 || ageMs >= freshMs || !cursorMatches)
        return !stillBusy && waitedMs >= 300 ? Screenshot::StillSession : Screenshot::Wait;
    return waitedMs >= 200 ? Screenshot::CachedFrame : Screenshot::Wait;
}

constexpr bool resizeSettled(bool samePendingSize, qint64 elapsedMs)
{
    return samePendingSize && elapsedMs >= 500;
}
}
