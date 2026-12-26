#pragma once

#include "capture/FramePollPolicy.h"

// What one capture session is doing. The worker acts on a change of state in
// one place (FramePumpWorker::enter); this header only decides, so every
// situation can be checked without Windows.
namespace CaptureSession {

enum class State {
    Live,        // frames arrive
    Still,       // the picture does not change; it is recorded on
    Hidden,      // minimised, hidden or on another desktop: recording pauses
    Rebuilding,  // needs a new pipeline, nothing failed (window back, new size)
    Failed,      // stopped by a fault; ReplayRetryPolicy decides when to try again
    TargetLost   // the window or its process is gone
};

// The last three end a session: only a new pipeline continues from there.
constexpr bool polls(State state)
{
    return state == State::Live || state == State::Still || state == State::Hidden;
}

constexpr bool records(State state)
{
    return state == State::Live || state == State::Still;
}

struct Facts {
    bool targetAlive = true;
    bool windowAvailable = true;
    qint64 pictureAgeMs = 0;     // since the last new frame
    bool newFrame = false;       // one arrived after the window came back
    qint64 backForMs = 0;        // how long the window has been available again
    bool recording = true;       // false: screenshots only, no footage to join
    bool oneShotBusy = false;    // a one-shot screenshot still uses this session
};

constexpr State next(State now, const Facts& facts)
{
    if (!polls(now))
        return now;
    if (!facts.targetAlive)
        return State::TargetLost;
    if (!facts.windowAvailable)
        return State::Hidden;
    if (now == State::Hidden) {
        // A window that comes back without changing sends nothing. A new
        // session always starts with its current content, so do not wait for
        // a frame forever. The rebuild would cancel a one-shot screenshot in
        // flight (#37): that finishes first.
        const bool back = facts.newFrame || facts.backForMs >= FramePollPolicy::freshMs;
        if (!back || facts.oneShotBusy)
            return State::Hidden;
        return facts.recording ? State::Rebuilding : State::Live;
    }
    return facts.pictureAgeMs >= FramePollPolicy::stillMs ? State::Still : State::Live;
}

} // namespace CaptureSession
