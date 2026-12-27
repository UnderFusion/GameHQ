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

// A screenshot request waiting for its frame and a one-shot picture session
// polling its own capture both still use this session. A rebuild stops
// polling and would cancel the picture (#37, #aud6), so every rebuild that is
// not a fault waits for them and replays its request afterwards.
constexpr bool oneShotBusy(bool screenshotPending, bool stillCapture)
{
    return screenshotPending || stillCapture;
}

// The user moved to another Windows output while desktop audio is recorded.
// Every source delivers the same format, so a device that opens in the same
// format is adopted in place; anything else needs a new pipeline.
enum class Endpoint {
    Ignore,              // no desktop recording, or already on that device
    Swap,                // same format: the recording moves there in place
    Rebuild,             // stop polling and build a new pipeline now
    RebuildAfterOneShot  // let the pending or running picture finish first
};

struct EndpointFacts {
    bool recording = true;        // desktop audio and a replay recorder are running
    bool sameEndpoint = false;    // the pipeline already records the reported device
    bool formatMatches = false;   // the new device opened with the same format
    bool screenshotPending = false;
    bool stillCapture = false;
};

constexpr Endpoint endpointChange(const EndpointFacts& facts)
{
    if (!facts.recording || facts.sameEndpoint)
        return Endpoint::Ignore;
    if (facts.formatMatches)
        return Endpoint::Swap;
    return oneShotBusy(facts.screenshotPending, facts.stillCapture)
        ? Endpoint::RebuildAfterOneShot : Endpoint::Rebuild;
}

struct Facts {
    bool targetAlive = true;
    bool windowAvailable = true;
    qint64 pictureAgeMs = 0;     // since the last new frame
    bool newFrame = false;       // one arrived after the window came back
    qint64 backForMs = 0;        // how long the window has been available again
    bool recording = true;       // false: screenshots only, no footage to join
    bool oneShotBusy = false;    // oneShotBusy(): a picture still uses this session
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
