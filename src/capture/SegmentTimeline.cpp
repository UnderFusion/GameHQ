#include "capture/SegmentTimeline.h"

#include <QDebug>

#include <algorithm>

void SegmentTimeline::start(long long segmentTicks, long long frameInterval)
{
    *this = SegmentTimeline();
    m_segTicks = segmentTicks;
    m_frameInterval = frameInterval;
}

bool SegmentTimeline::frameDue(qint64 sampleTime100ns) const
{
    if (m_lastVideoPts < 0)
        return true;
    const long long gpts = sampleTime100ns - m_originTime;
    // A held picture may already be newer than a late frame. Time never goes
    // back: the encoder and the file both need increasing timestamps.
    if (gpts <= m_lastVideoPts)
        return false;
    // fps throttle: schedule-anchored. Accept a frame once it is within half
    // an interval of its due time - a 60 Hz source feeding a 30 fps target
    // then locks onto every 2nd frame instead of beating between 33/50 ms
    // gaps (visible judder in saved clips).
    return m_lastSegPts < 0 || gpts + m_frameInterval / 2 >= m_nextDuePts;
}

long long SegmentTimeline::acceptFrame(qint64 sampleTime100ns)
{
    if (m_originTime < 0)
        m_originTime = sampleTime100ns;
    m_lastGlobalPts = std::max(0LL, sampleTime100ns - m_originTime);
    return m_lastGlobalPts;
}

void SegmentTimeline::rebaseSegment(long long gpts)
{
    if (!m_rebaseOnNextFrame)
        return;
    // First frame after a roll/snapshot reopen: make it EXACTLY t=0 of
    // the new segment. Without this every segment started ~one frame
    // late, and the exporter's concat then inserted that gap at every
    // segment boundary — a periodic hitch in saved clips.
    m_segStartPts = gpts;
    m_rebaseOnNextFrame = false;
}

void SegmentTimeline::frameRecorded(long long gpts)
{
    m_lastVideoPts = gpts;
    m_lastSegPts = gpts - m_segStartPts;
    // Schedule-anchored cadence: advance by exactly one interval so acceptance
    // stays locked to the fps grid. After a source stall (loading screen),
    // resync forward instead of burst-accepting to "catch up" on a timeline
    // the game never rendered.
    m_nextDuePts += m_frameInterval;
    if (m_nextDuePts <= gpts)
        m_nextDuePts = gpts + m_frameInterval;
}

std::optional<long long> SegmentTimeline::stillPictureEnd(qint64 nextTime100ns)
{
    if (m_lastSegPts < 0)
        return std::nullopt;
    const long long next = nextTime100ns - m_originTime;
    // The last frame of a segment only lasts one nominal interval.
    const long long last = next - m_frameInterval;
    if (!rollDueAt(next) || last <= m_lastVideoPts + m_frameInterval / 2)
        return std::nullopt;
    m_lastGlobalPts = last;
    return last;
}

void SegmentTimeline::segmentReopened()
{
    m_segStartPts = m_lastGlobalPts;   // provisional base until the next frame
    m_lastSegPts  = -1;
    m_rebaseOnNextFrame = true;        // next frame becomes exactly t=0 (IDR)
}

bool SegmentTimeline::audioArrived(qint64 audioTime100ns, long long* silenceUntil)
{
    *silenceUntil = -1;
    // Audio shares the VIDEO origin (caller passes both streams on one
    // clock), so the AAC track lines up with the frames instead of starting
    // its own timeline at whatever moment the first audio packet arrived.
    if (m_originTime < 0)
        return false;   // no video frame yet — nothing to sync against
    const long long wall = audioTime100ns - m_originTime;
    if (wall < 0)
        return false;   // predates the first video frame — drop

    // Audio PTS comes from a CONTINUOUS SAMPLE CLOCK, not the poll wall
    // clock. Poll timestamps bunch up after any capture stall (the segment
    // roll, a busy tick): a burst of drained packets used to arrive with
    // near-identical times and the monotonic guard threw them away —
    // measured ~330-520 ms audio holes at every 5 s boundary of saved clips,
    // audible/visible as the clip "pausing" every few seconds. The clock
    // anchors on the first packet, advances by exactly numFrames/rate per
    // packet, and re-anchors only on real drift (device stall > 0.5 s).
    // A forward gap is real silence (loopback sends nothing while no stream
    // renders) and is filled with zeros so the track stays continuous.
    if (m_audioClockPts < 0) {
        m_audioClockPts = wall;
    } else if (wall - m_audioClockPts > kAudioGapFill100ns) {
        *silenceUntil = wall;
    }
    // A wall time BEHIND the sample clock (the device clock jumped back when
    // the endpoint was rebuilt, or a silent tail filled the track past real
    // time) is never corrected by pulling the clock down: this packet would
    // then be stamped before the ones already written into the open segment,
    // and both the muxer and the player need increasing times. The sample
    // clock carries on instead and audioCorrection() lets the wall catch up.
    return true;
}

int SegmentTimeline::audioCorrection(qint64 audioTime100ns) const
{
    if (m_originTime < 0 || m_audioClockPts < 0)
        return 0;
    const long long lead = m_audioClockPts - (audioTime100ns - m_originTime);
    return lead > kAudioInStep100ns ? -1 : lead < -kAudioInStep100ns ? 1 : 0;
}

std::optional<long long> SegmentTimeline::silencePadding(qint64 audioTime100ns)
{
    if (m_originTime < 0)
        return std::nullopt;
    const long long wall = audioTime100ns - m_originTime;
    if (wall <= 0)
        return std::nullopt;
    if (m_audioClockPts < 0)
        m_audioClockPts = 0;   // silent from the first video frame
    if (wall - m_audioClockPts > kAudioGapFill100ns)
        return wall;
    return std::nullopt;
}

std::optional<long long> SegmentTimeline::silentTail() const
{
    if (m_audioClockPts >= 0 && m_lastGlobalPts - m_audioClockPts > kAudioGapFill100ns)
        return m_lastGlobalPts;
    return std::nullopt;
}

bool SegmentTimeline::skipAudioStall(long long untilPts)
{
    if (untilPts - m_audioClockPts <= kAudioMaxGapFill100ns)
        return false;
    qInfo() << "SegmentRecorder: audio clock re-anchored after a"
            << (untilPts - m_audioClockPts) / 10000 << "ms stall instead of filling it";
    m_audioClockPts = untilPts;
    return true;
}

long long SegmentTimeline::advanceAudio(unsigned numFrames, unsigned rate)
{
    const long long gpts = m_audioClockPts;
    m_audioClockPts += (static_cast<long long>(numFrames) * 10000000LL) / rate;
    return gpts;
}

std::optional<long long> SegmentTimeline::audioSegmentPts(long long gpts) const
{
    // After a save, the next video frame establishes the new origin. Never
    // write against the provisional one: the next packet could go backwards.
    if (awaitingFirstFrame())
        return std::nullopt;
    long long segPts = gpts - m_segStartPts;
    if (segPts < 0) {
        // Boundary packet straddling the rebase — clamp instead of dropping
        // (at most ~one packet, keeps the sample clock unbroken).
        if (segPts < -m_frameInterval)
            return std::nullopt;
        segPts = 0;
    }
    // After a stall the re-anchored audio can run ahead of a segment whose
    // video has not rolled yet. Written there it would stretch the segment
    // across the whole stall; the next video frame rolls and rebases.
    if (segPts > m_segTicks + kAudioMaxGapFill100ns)
        return std::nullopt;
    return segPts;
}
