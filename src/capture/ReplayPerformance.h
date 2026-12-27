#pragma once

#include <QString>
#include <QVariantMap>
#include <QtGlobal>

namespace ReplayPerformance {
constexpr qint64 MiB = 1024 * 1024;

// Approximate one ring, including the open segment, AAC and container overhead.
constexpr qint64 estimate(int rate, int length, int segment)
{
    const auto seconds = qBound(5, length, 7200) + qBound(1, segment, 60);
    return (qBound(1, rate, 500) * 125000LL + 32000) * seconds * 105 / 100;
}

constexpr qint64 reserve(int rate, int length, int segment)
{
    // Allow time for a space check and segment rollover, without requiring
    // a second full ring on disk when the buffer is already populated.
    const auto projected = estimate(rate, length, segment);
    return qMax<qint64>(512 * MiB, qMin(projected, estimate(rate, 15, segment)) + projected / 20);
}

// A suspended machine or a removed GPU can leave a pool that succeeds but
// never supplies another frame.
constexpr bool interrupted(qint64 elapsedMs, bool deviceRemoved)
{
    return elapsedMs > 15000 || deviceRemoved;
}

struct Health {
    int noOutput = 0;
    int outOfSync = 0;
    quint64 lastWritten = 0;

    // Evaluate once a second. Only count an output stall while frames arrive.
    bool observe(int received, quint64 written, bool audio, qint64 driftMs)
    {
        noOutput = received && written == lastWritten ? qMin(noOutput + 1, 5) : 0;
        outOfSync = audio && received && qAbs(driftMs) > 250 ? qMin(outOfSync + 1, 5) : 0;
        lastWritten = written;
        return noOutput >= 5 || outOfSync >= 5;
    }
};

// Recording quality is defined here once: the encoder arguments, the settings
// page's preset labels and its storage estimate all resolve through it.
namespace Quality {
struct Profile {
    int fps;
    int bitrateMbps;
};

// Remembered per game under "replay.profile.<path hash>".
constexpr int DefaultProfile = 0;
constexpr int BalancedProfile = 1;
constexpr int HighProfile = 2;

// Defaults for the global replay.fps and replay.bitrate_mbps options.
constexpr Profile Default{30, 14};
constexpr Profile Balanced{30, 8};
constexpr Profile High{60, 20};

// The settings a remembered profile index stands for.
constexpr Profile preset(int profile)
{
    return profile == BalancedProfile ? Balanced
         : profile == HighProfile ? High : Default;
}

// What recording passes to the encoder: a remembered per-game preset overrides
// the global options; hand-edited global values are clamped first.
constexpr Profile resolve(int profile, int configFps, int configBitrate)
{
    if (profile == BalancedProfile || profile == HighProfile)
        return preset(profile);
    return Profile{qBound(1, configFps, 240), qBound(1, configBitrate, 500)};
}
} // namespace Quality
// What the session was doing during a poll gap, so an idle or hidden window
// is never mistaken for a slow worker or a slow save.
enum class PollActivity { Live, Still, Hidden };

// One bounded stage counter: a saturating worst-case duration in milliseconds.
// Fixed size, no strings and no growing history.
struct StageTiming {
    static constexpr qint64 kMaxMs = 60 * 60 * 1000;
    static constexpr int kMaxSamples = 1000000;

    qint64 worstMs = 0;
    int samples = 0;

    void add(qint64 ms)
    {
        if (ms < 0)
            return;
        worstMs = qMax(worstMs, qMin(ms, kMaxMs));
        samples = qMin(samples + 1, kMaxSamples);
    }

    void reset() { worstMs = 0; samples = 0; }
};

// Numeric-only stage timings for one capture session. Owned by the pipeline,
// so a new session starts from zero (FramePumpPipeline.h).
struct SessionTimings {
    StageTiming pollLive;      // worker tick gap while frames are current
    StageTiming pollStill;     // static/idle picture (paused game, desktop)
    StageTiming pollHidden;    // minimised, hidden or another desktop
    StageTiming snapshotRoll;  // segment finalize + ring freeze
    StageTiming remux;         // concat of the frozen segments
    StageTiming publish;       // finalize + rename into the gallery

    void observePoll(qint64 gapMs, PollActivity activity)
    {
        switch (activity) {
        case PollActivity::Live:   pollLive.add(gapMs);   break;
        case PollActivity::Still:  pollStill.add(gapMs);  break;
        case PollActivity::Hidden: pollHidden.add(gapMs); break;
        }
    }

    void reset()
    {
        pollLive.reset();
        pollStill.reset();
        pollHidden.reset();
        snapshotRoll.reset();
        remux.reset();
        publish.reset();
    }

    // Local report only: fixed numeric keys, no paths, titles or identifiers.
    QVariantMap report() const
    {
        return {
            { QStringLiteral("pollLiveMs"), pollLive.worstMs },
            { QStringLiteral("pollStillMs"), pollStill.worstMs },
            { QStringLiteral("pollHiddenMs"), pollHidden.worstMs },
            { QStringLiteral("snapshotMs"), snapshotRoll.worstMs },
            { QStringLiteral("remuxMs"), remux.worstMs },
            { QStringLiteral("publishMs"), publish.worstMs },
        };
    }
};
}
