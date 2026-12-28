#pragma once

#include <QtGlobal>

#include <optional>

// The clock arithmetic of one recording: which frames are due, when a segment
// is full, and where each frame and audio packet lands. No media, no files.
//
// All values are 100-ns ticks. Callers pass capture times on one monotonic
// clock; "gpts" is that time counted from the first recorded frame, and a
// segment time is counted from the start of the open segment.
class SegmentTimeline
{
public:
    void start(long long segmentTicks, long long frameInterval);

    long long segmentTicks() const { return m_segTicks; }
    long long frameInterval() const { return m_frameInterval; }
    long long segmentStart() const { return m_segStartPts; }
    // Video span of the open segment, or -1 while it has no frame.
    long long lastSegmentPts() const { return m_lastSegPts; }
    // Capture time of the newest recorded frame, or -1 before the first.
    qint64 lastFrameTime() const { return m_lastVideoPts < 0 ? -1 : m_originTime + m_lastVideoPts; }
    // The open segment has no video yet (just started or rolled by a save).
    bool awaitingFirstFrame() const { return m_lastVideoPts < 0 || m_rebaseOnNextFrame; }

    // --- video
    bool frameDue(qint64 sampleTime100ns) const;
    // Accept a due frame: the first one sets the origin. Returns its gpts.
    long long acceptFrame(qint64 sampleTime100ns);
    // The first frame after a roll starts its segment.
    void rebaseSegment(long long gpts);
    // The frame is on its way into the segment.
    void frameRecorded(long long gpts);
    // Where the old, still picture must be shown once more before a frame at
    // nextTime100ns starts a new segment; empty when it need not be.
    std::optional<long long> stillPictureEnd(qint64 nextTime100ns);

    // --- segments
    bool rollDue() const { return rollDueAt(m_lastGlobalPts); }
    void segmentReopened();

    // --- audio: a continuous sample clock on the video timeline
    // Anchor the clock on the first packet; it only ever moves forward.
    // False: drop the packet. A silenceUntil of 0 or more asks for silence up
    // to that gpts first.
    bool audioArrived(qint64 audioTime100ns, long long* silenceUntil);
    // A sound card's clock never runs at exactly the speed of ours: within hours
    // the samples would lead or trail the picture by more than a second. Ask
    // after audioArrived(): -1 leave one sample frame of this packet out, 1 play
    // one twice, 0 in step.
    int audioCorrection(qint64 audioTime100ns) const;
    // How far to pad while no packets arrive; empty when there is no real gap.
    std::optional<long long> silencePadding(qint64 audioTime100ns);
    // How far to fill the open segment before it closes.
    std::optional<long long> silentTail() const;
    // True when the gap is a stall: the clock jumps over it, nothing to fill.
    bool skipAudioStall(long long untilPts);
    // Audio frames still missing before untilPts; 0 or less when none.
    long long audioFramesUntil(long long untilPts, unsigned rate) const
    {
        return (untilPts - m_audioClockPts) * rate / 10000000LL;
    }
    // Advance the clock by one packet. Returns the packet's own gpts.
    long long advanceAudio(unsigned numFrames, unsigned rate);
    // Time of a packet inside the open segment; empty when it does not belong.
    std::optional<long long> audioSegmentPts(long long gpts) const;
    qint64 audioDriftMs() const
    {
        return m_audioClockPts < 0 ? 0 : (m_audioClockPts - m_lastGlobalPts) / 10000;
    }

private:
    // Forward audio gaps longer than this are real silence and get zero-filled.
    static constexpr long long kAudioGapFill100ns = 1000000;   // 100 ms
    // Sound this close to the picture is in step.
    static constexpr long long kAudioInStep100ns = 300000;     // 30 ms
    // Past this a gap is not silence to fill but a stall (sleep, a frozen
    // capture, a suspended process): the audio clock re-anchors instead, or
    // waking from hours of sleep would encode hours of zeros in one call.
    static constexpr long long kAudioMaxGapFill100ns = 20000000;   // 2 s

    bool rollDueAt(long long gpts) const { return gpts - m_segStartPts >= m_segTicks; }

    long long m_segTicks = 50000000;         // segmentSeconds * 1e7
    long long m_frameInterval = 333333;      // 1e7 / fps

    // global = since first frame
    long long m_originTime    = -1;
    long long m_segStartPts   = 0;
    long long m_lastSegPts    = -1;
    long long m_nextDuePts    = 0;           // schedule-anchored fps throttle
    long long m_lastGlobalPts = 0;
    long long m_lastVideoPts  = -1;          // newest recorded frame; never goes back
    bool      m_rebaseOnNextFrame = false;   // first frame after reopen = exact t=0

    // Continuous SAMPLE-COUNT clock (100-ns ticks on the video timeline).
    // Anchored on the first packet, advanced by numFrames/rate per packet and
    // never moved backwards: a wall clock that jumps back (new endpoint, a
    // silent tail ahead of real time) must not rewind audio already written.
    // Never derived from poll timestamps — those bunch up after a stall and
    // used to get dropped.
    long long m_audioClockPts = -1;
};
