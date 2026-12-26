#pragma once

#include <QTimer>

// How often a polling backend (XInput, WinMM) looks for a pad nobody announced.
// Arrivals are announced by the Raw Input backend's topology hint, so its timer
// is only a safety net, and every scan of absent devices costs driver calls.
// It therefore runs at the backend's quick rate for a while whenever a pad may
// be on its way (start, a hint, a disconnect) and slows down once nothing came.
// It never stops: a pad that shows up without any hint is still found.
class RescanCadence
{
public:
    static constexpr int kQuickScans = 10;
    static constexpr int kIdleIntervalMs = 15000;

    RescanCadence(QTimer* timer, int quickIntervalMs)
        : m_timer(timer)
        , m_quickIntervalMs(quickIntervalMs)
    {
        expectArrival();
    }

    void expectArrival()
    {
        m_quickScansLeft = kQuickScans;
        m_timer->setInterval(m_quickIntervalMs);
    }

    // One safety-net tick ran.
    void scanned()
    {
        if (m_quickScansLeft > 0 && --m_quickScansLeft == 0)
            m_timer->setInterval(kIdleIntervalMs);
    }

private:
    QTimer* m_timer;
    int m_quickIntervalMs;
    int m_quickScansLeft = 0;
};
