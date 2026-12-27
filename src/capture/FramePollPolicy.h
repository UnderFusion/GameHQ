#pragma once

#include <QSize>
#include <QtGlobal>

namespace FramePollPolicy {
inline constexpr qint64 freshMs = 2000;
// No new frame for this long: the picture stands still (a menu, an idle
// window), Windows sends nothing until it changes.
inline constexpr qint64 stillMs = 100;
// How often an unchanged picture is recorded again.
inline constexpr qint64 holdMs = 200;
// Held pictures stay this far behind the clock, like real frames do, so a
// frame already on its way is not overtaken.
inline constexpr qint64 holdDelayMs = 30;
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

// Whether the current picture must be recorded without a new frame.
// newerPicture: the last frame was skipped by the target rate and nothing
// followed it. segmentEmpty: a save or start left a segment without video.
constexpr bool holdDue(qint64 pictureAgeMs, qint64 sinceRecordedMs, bool newerPicture, bool segmentEmpty)
{
    return pictureAgeMs >= stillMs && (newerPicture || segmentEmpty || sinceRecordedMs >= holdMs);
}

// A static window may send only one frame at its new size. Observe changes
// while draining the pool, but check the deadline on every poll.
struct PendingResize {
    QSize content;
    QSize client;
    qint64 sinceMs = 0;

    void observe(QSize frame, QSize crop, qint64 nowMs)
    {
        if (content != frame || client != crop)
            *this = {frame, crop, nowMs};
    }
    bool active() const { return !content.isEmpty(); }
    bool due(qint64 nowMs) const { return active() && nowMs - sinceMs >= 500; }
};
}
