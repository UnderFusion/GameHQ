#pragma once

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
}
