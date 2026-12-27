#pragma once

#include <QString>
#include <QtGlobal>

// One screenshot request in flight on the worker (#aud6).
//
// A press used to be remembered in four unrelated places: a pending flag, a
// request id and a timer on the worker, and the one-shot session on the
// pipeline. A frame, a timeout, a cancel and a teardown could each complete
// the same press, and a one-shot session that never got a frame held
// oneShotBusy() true for good. This object is the single owner of the
// request: its phase (pending on the live session, or a one-shot still
// session), its id and when each phase started. Every event returns at most
// one outcome and leaves the request idle, so a late edge finds nothing left
// to complete.
//
// It makes no capture decision and touches no Windows object: CaptureSession
// still decides the session state, FramePollPolicy still decides when a
// pending request needs the one-shot session, and the worker keeps every
// WGC/D3D pointer.
class ScreenshotRequest
{
public:
    enum class Phase {
        Idle,     // nothing in flight
        Pending,  // armed; waiting for a fresh frame on the live session
        Still     // the one-shot still session is delivering its first frame
    };

    enum class OutcomeKind {
        None,     // the event changed the phase (or was ignored) and ended nothing
        Ready,    // a frame answered the request; the caller reads its pixels
        Failed,   // the request ended without a picture; reason says why
        Silent    // the GUI withdrew the press; the caller reports nothing
    };

    struct Outcome {
        OutcomeKind kind = OutcomeKind::None;
        quint64 requestId = 0;
        QString reason;       // Failed only

        bool completed() const { return kind != OutcomeKind::None; }
    };

    // A one-shot still session that delivers no frame ends itself after this
    // long. The GUI's backstop cancels a press at 5000 ms; ending here first
    // frees oneShotBusy() (a rebuild or a deferred output waiting on it) while
    // the GUI still owns the user-visible failure.
    static constexpr qint64 stillTimeoutMs = 2000;

    Phase phase() const { return m_phase; }
    bool idle() const { return m_phase == Phase::Idle; }
    bool pending() const { return m_phase == Phase::Pending; }
    bool still() const { return m_phase == Phase::Still; }
    quint64 requestId() const { return m_requestId; }
    // Milliseconds spent in the current phase (0 when idle).
    qint64 waitedMs(qint64 nowMs) const
    {
        return m_phase == Phase::Idle ? 0 : qMax<qint64>(0, nowMs - m_startedMs);
    }
    qint64 stillWaitedMs(qint64 nowMs) const
    {
        return m_phase == Phase::Still ? qMax<qint64>(0, nowMs - m_stillStartMs) : 0;
    }

    // Start event: arms a press. needsStill is screenshotNeedsStillCapture():
    // the live session's pointer policy is not the one this picture wants, so
    // the request enters Still at once. Returns the phase entered, or Idle
    // when a request is already in flight — the caller rejects the new press
    // and this request is left untouched.
    Phase start(quint64 requestId, qint64 nowMs, bool needsStill)
    {
        if (m_phase != Phase::Idle)
            return Phase::Idle;
        m_requestId = requestId;
        m_startedMs = nowMs;
        m_stillStartMs = nowMs;
        m_phase = needsStill ? Phase::Still : Phase::Pending;
        return m_phase;
    }

    // Pending -> Still when FramePollPolicy chose the one-shot session.
    bool beginStill(qint64 nowMs)
    {
        if (m_phase != Phase::Pending)
            return false;
        m_phase = Phase::Still;
        m_stillStartMs = nowMs;
        return true;
    }

    // A fresh live frame answered the pending request. Ignored in every other
    // phase: a still session's pixels come from its own pool, and a frame
    // after the request ended is late.
    Outcome frame()
    {
        if (m_phase != Phase::Pending)
            return {};
        return end(OutcomeKind::Ready);
    }

    // The one-shot session delivered a readable frame.
    Outcome stillFrame()
    {
        if (m_phase != Phase::Still)
            return {};
        return end(OutcomeKind::Ready);
    }

    // The capture could not deliver the picture (start failed, pixels
    // unreadable, pool stopped). Ends Pending or Still.
    Outcome failed(const QString& reason)
    {
        if (m_phase == Phase::Idle)
            return {};
        return end(OutcomeKind::Failed, reason);
    }

    // Timeout event. Only a still session times out here: a pending request is
    // FramePollPolicy's to escalate to Still or to a cached frame.
    Outcome timeout(qint64 nowMs)
    {
        if (m_phase != Phase::Still || stillWaitedMs(nowMs) < stillTimeoutMs)
            return {};
        return end(OutcomeKind::Failed, QStringLiteral("Windows capture stopped delivering frames"));
    }

    // Cancel event from the GUI; only the request with this id ends.
    Outcome cancel(quint64 requestId)
    {
        if (m_phase == Phase::Idle || m_requestId != requestId)
            return {};
        return end(OutcomeKind::Silent);
    }

    // Teardown / generation change: the session or target this request
    // belonged to is gone.
    Outcome teardown(const QString& reason)
    {
        if (m_phase == Phase::Idle)
            return {};
        return end(OutcomeKind::Failed, reason);
    }

private:
    Outcome end(OutcomeKind kind, const QString& reason = {})
    {
        const Outcome outcome{kind, m_requestId, reason};
        m_phase = Phase::Idle;
        m_requestId = 0;
        m_startedMs = 0;
        m_stillStartMs = 0;
        return outcome;
    }

    Phase m_phase = Phase::Idle;
    quint64 m_requestId = 0;
    qint64 m_startedMs = 0;
    qint64 m_stillStartMs = 0;
};
