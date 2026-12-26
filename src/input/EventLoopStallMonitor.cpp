#include "input/EventLoopStallMonitor.h"

#include <QDebug>
#include <QTimer>

#include <algorithm>

namespace {
constexpr int kBeatMs = 250;
// A beat this late means the main thread stopped serving events long enough
// to be felt: 16 ms is one lost 60 Hz frame, 30–80 ms is the "mouse hitches"
// range users actually report. 50 ms catches those without counting every
// dropped frame.
constexpr qint64 kStallThresholdMs = 50;
// From here on a stall reads as a freeze and is logged on its own.
constexpr qint64 kLongStallMs = 250;
constexpr qint64 kSummaryMs = 5 * 60 * 1000;

QString describe(const char* label)
{
    return label ? QLatin1String(label) : QStringLiteral("unlabelled work");
}
}

EventLoopStallMonitor::EventLoopStallMonitor(QObject* parent)
    : QObject(parent)
{
    auto* timer = new QTimer(this);
    timer->setTimerType(Qt::CoarseTimer);
    timer->setInterval(kBeatMs);
    connect(timer, &QTimer::timeout, this, &EventLoopStallMonitor::beat);
    m_clock.start();
    timer->start();
}

EventLoopStallMonitor::~EventLoopStallMonitor()
{
    if (!m_shortStalls.isEmpty())
        qWarning().noquote() << takeSummary(m_clock.elapsed());
}

void EventLoopStallMonitor::beat()
{
    const qint64 now = m_clock.elapsed();
    const qint64 late = now - m_lastBeatMs - kBeatMs;
    m_lastBeatMs = now;
    const QStringList lines = observe(late, MainThreadScope::takeLongest(), now);
    for (const QString& line : lines)
        qWarning().noquote() << line;
}

QStringList EventLoopStallMonitor::observe(qint64 lateMs, const MainThreadScope::Work& work,
                                           qint64 nowMs)
{
    QStringList lines;
    if (lateMs >= kStallThresholdMs) {
        const qint64 workMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(work.time).count();
        // Work that filled less than half of the stall did not cause it.
        const char* cause = workMs * 2 >= lateMs ? work.label : nullptr;
        if (lateMs >= kLongStallMs) {
            QString line = QStringLiteral("Perf: GUI event loop stalled ~%1 ms during %2")
                               .arg(lateMs).arg(describe(cause));
            if (cause)
                line += QStringLiteral(" (%1 ms)").arg(workMs);
            lines.append(line);
        } else {
            if (m_shortStalls.isEmpty())
                m_firstShortMs = nowMs;
            ++m_shortStalls[cause];
            m_worstShortMs = std::max(m_worstShortMs, lateMs);
        }
    }
    if (!m_shortStalls.isEmpty() && nowMs - m_firstShortMs >= kSummaryMs)
        lines.append(takeSummary(nowMs));
    return lines;
}

QString EventLoopStallMonitor::takeSummary(qint64 nowMs)
{
    int total = 0;
    auto most = m_shortStalls.cbegin();
    for (auto it = m_shortStalls.cbegin(); it != m_shortStalls.cend(); ++it) {
        total += it.value();
        if (it.value() > most.value())
            most = it;
    }
    const QString line =
        QStringLiteral("Perf: %1 short GUI event loop stall(s) in %2 s, worst ~%3 ms, "
                       "most often during %4 (%5)")
            .arg(total).arg((nowMs - m_firstShortMs) / 1000).arg(m_worstShortMs)
            .arg(describe(most.key())).arg(most.value());
    m_shortStalls.clear();
    m_worstShortMs = 0;
    return line;
}
