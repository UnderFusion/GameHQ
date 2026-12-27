#pragma once

#include "capture/ReplayBufferState.h"
#include "capture/ReplayEncodeLimits.h"

// Why a replay session stopped or never started. The type decides what
// happens next; the reason texts are only for people and logs.
enum class ReplayFault {
    None,
    WindowTooSmall,
    RecorderFailed,
    AudioFailed,
    CaptureFailed,       // also sleep and a removed or reset graphics card
    WindowUnavailable,   // nothing broke: it starts once the window is back
    LowSpace,            // resumes on its own when space is back
    UpdatePending        // resumes when the update is cancelled
};

// The one place that answers "it failed, and now?" (GUI thread). A recording
// that breaks is rebuilt at once a few times. A start that fails, or a
// recording that keeps breaking, waits longer after every try. Nothing is
// given up: a changed setting or device clears the waits.
class ReplayRetryPolicy
{
public:
    enum class Action { RebuildNow, Wait };

    // key: one window at one size (FramePumpService::replayStartKey).
    Action failed(const QString& key, ReplayFault fault, bool wasRecording, qint64 nowMs)
    {
        if (fault == ReplayFault::WindowUnavailable || fault == ReplayFault::LowSpace
            || fault == ReplayFault::UpdatePending)
            return Action::Wait;
        // Once a window is waiting out delays, a short-lived success does not
        // earn it immediate rebuilds again.
        if (wasRecording && !m_waits.remembers(key, nowMs) && m_rebuilds.allow(nowMs))
            return Action::RebuildNow;
        m_waits.failed(key, nowMs, firstDelayMs(fault));
        return Action::Wait;
    }
    void recording(const QString& key, qint64 nowMs) { m_waits.running(key, nowMs); }
    bool blocked(const QString& key, qint64 nowMs) const { return m_waits.blocked(key, nowMs); }
    void clear()
    {
        m_waits.clear();
        m_rebuilds = {};
    }

    // An encoder that refuses a window refuses it again; sound and capture
    // usually come back within seconds.
    static constexpr qint64 firstDelayMs(ReplayFault fault)
    {
        return fault == ReplayFault::RecorderFailed || fault == ReplayFault::WindowTooSmall
            ? ReplayEncodeLimits::StartBackoff::kFirstRetryMs : 5000;
    }

private:
    ReplayEncodeLimits::StartBackoff m_waits;
    ReplayBufferState::AudioRearmBudget m_rebuilds;
};
