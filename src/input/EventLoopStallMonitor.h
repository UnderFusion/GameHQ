#pragma once
#include "core/MainThreadScope.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QStringList>

// Cheap GUI event-loop stall detector (GitHub stutter report follow-up). A
// coarse heartbeat timer measures its own lateness: a beat arriving ≥ 50 ms
// after its interval means the main thread was busy or blocked that long,
// and everything it services — queued events, timers, and formerly the
// WH_MOUSE_LL mouse hook — waited too. Stalls are logged with the same
// "Perf:" prefix as the slow-poll reports (PerfTrace) so one log shows
// whether a mouse hitch, a slow backend call and an event-loop stall line
// up in time. A stall of 250 ms or more gets its own line naming the
// MainThreadScope that filled it; shorter ones are counted and summarised
// every five minutes. Costs one timer wakeup per beat and nothing else.
class EventLoopStallMonitor : public QObject
{
    Q_OBJECT
public:
    explicit EventLoopStallMonitor(QObject* parent = nullptr);
    ~EventLoopStallMonitor() override;

    // One beat: how late it came, the longest labelled work since the previous
    // beat, and the current time. Returns the log lines that are due.
    QStringList observe(qint64 lateMs, const MainThreadScope::Work& work, qint64 nowMs);

private:
    void beat();
    QString takeSummary(qint64 nowMs);

    QElapsedTimer m_clock;
    qint64 m_lastBeatMs = 0;
    // Short stalls since the last summary, by label (null: no labelled work).
    QHash<const char*, int> m_shortStalls;
    qint64 m_firstShortMs = 0;
    qint64 m_worstShortMs = 0;
};
