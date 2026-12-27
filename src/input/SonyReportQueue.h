#pragma once
#include "input/SonyReportLayout.h"

#include <QByteArray>
#include <QMutex>
#include <QVector>
#include <QtGlobal>

// Hand-off of direct-HID state reports from one SonyHidReader worker to the
// GUI thread (aud3-p3). Posting one queued call per report meant a GUI stall
// replayed every stale stick sample afterwards, one event at a time; this
// queue keeps at most one drain call outstanding and collapses what piles up.
//
// Coalescing rule: every report carries an edge key — everything parseReport
// turns into a discrete control (report id, the three button bytes, and the
// stick-navigation zone of each axis that drives a direction). A report whose
// key equals the previous report's replaces the newest pending entry (sticks
// and triggers are latest-wins); a report with a different key is appended,
// so every button / stick-direction edge is delivered in order. Same key =>
// identical decoded control state, so the collapse is lossless for edges.
//
// Bounded: once `capacity` entries are pending, the oldest one is dropped to
// make room (counted in overflowCount()). The newest report — the current
// state — is never dropped, so the consumer always converges on it.
//
// Thread-safe. One producer (the reader worker) and one consumer (GUI thread)
// are the intended use; any number of either is safe.
class SonyReportQueue
{
public:
    static constexpr int kDefaultCapacity = 128;

    explicit SonyReportQueue(int capacity = kDefaultCapacity);

    // Producer. Queues `report` under `edgeKey`. Returns true when the caller
    // must post one drain call: no drain was outstanding and one now is.
    bool push(const QByteArray& report, quint64 edgeKey);

    // Consumer, from the posted drain call. Takes every pending report in
    // arrival order and clears the outstanding mark under the same lock, so a
    // report pushed afterwards always asks for a new drain (no lost wakeup).
    QVector<QByteArray> takeAll(bool* lostEdges = nullptr);

    int pendingCount() const;
    quint64 overflowCount() const;

    // Edge key for a raw state report, 0 for a report parseReport would not
    // decode. Pure; callable from any thread.
    static quint64 edgeKey(const unsigned char* d, int len, SonyReportLayout::Family family);

    // Stick-navigation zone of one raw axis: 0 inside the leave threshold,
    // +-1 in the hysteresis band, +-2 beyond the enter threshold. Two values
    // in the same zone decode to the same direction bits for any prior state.
    static int navZone(int v);

private:
    struct Entry {
        QByteArray report;
        quint64 key = 0;
    };

    const int m_capacity;
    mutable QMutex m_mutex;
    QVector<Entry> m_pending;
    quint64 m_lastKey = 0;
    bool m_haveLastKey = false;
    bool m_drainOutstanding = false;
    bool m_lostEdges = false;
    quint64 m_overflow = 0;
};
