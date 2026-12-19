#include "input/SonyReportQueue.h"

#include <QMutexLocker>

#include <algorithm>
#include <utility>

SonyReportQueue::SonyReportQueue(int capacity)
    : m_capacity(std::max(1, capacity))
{
}

bool SonyReportQueue::push(const QByteArray& report, quint64 edgeKey)
{
    QMutexLocker lock(&m_mutex);
    const bool sameState = m_haveLastKey && edgeKey == m_lastKey;
    m_lastKey = edgeKey;
    m_haveLastKey = true;

    if (sameState && !m_pending.isEmpty()) {
        // No control changed since the newest pending report: it is stale,
        // this one supersedes it (sticks/triggers latest-wins).
        m_pending.last().report = report;
    } else {
        // A new control state (or nothing pending to merge into). If full,
        // drop the oldest entry; the newest state always survives.
        if (m_pending.size() >= m_capacity) {
            m_pending.removeFirst();
            ++m_overflow;
            m_lostEdges = true;
        }
        m_pending.append({report, edgeKey});
    }

    if (m_drainOutstanding)
        return false;
    m_drainOutstanding = true;
    return true;
}

QVector<QByteArray> SonyReportQueue::takeAll(bool* lostEdges)
{
    QMutexLocker lock(&m_mutex);
    m_drainOutstanding = false;
    if (lostEdges)
        *lostEdges = m_lostEdges;
    m_lostEdges = false;
    QVector<QByteArray> out;
    out.reserve(m_pending.size());
    for (Entry& e : m_pending)
        out.append(std::move(e.report));
    m_pending.clear();
    return out;
}

int SonyReportQueue::pendingCount() const
{
    QMutexLocker lock(&m_mutex);
    return int(m_pending.size());
}

quint64 SonyReportQueue::overflowCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_overflow;
}

int SonyReportQueue::navZone(int v)
{
    // Mirrors StickNav::axisActive: a side is active strictly beyond its
    // threshold (enter when not held, leave when held).
    const int off = v - SonyReportLayout::kStickNavCenter;
    const int mag = off < 0 ? -off : off;
    int zone = 0;
    if (mag > SonyReportLayout::kStickNavEnter)
        zone = 2;
    else if (mag > SonyReportLayout::kStickNavLeave)
        zone = 1;
    return off < 0 ? -zone : zone;
}

quint64 SonyReportQueue::edgeKey(const unsigned char* d, int len,
                                 SonyReportLayout::Family family)
{
    if (!d || len < 1)
        return 0;
    const auto o = SonyReportLayout::locate(d[0], family, len);
    // Same validity gate as parseReport: anything shorter is not decoded.
    if (!o.valid() || len < o.buttons + 3)
        return 0;
    // Only the button bits decodeButtons reads: byte 0 (hat + face), byte 1
    // (shoulders, trigger edges, Share/Options, L3/R3) and bit 0 of byte 2
    // (PS). The rest of byte 2 is a frame counter on DS4 (and unread
    // touchpad/mute bits on DualSense); keying on it would make every DS4
    // report an edge and nothing would ever collapse.
    quint64 key = d[0];
    key = (key << 8) | d[o.buttons];
    key = (key << 8) | d[o.buttons + 1];
    key = (key << 8) | (d[o.buttons + 2] & 0x01);
    // Zones of the axes decodeStickNav reads: LX, LY (D-pad) and RY (scroll).
    // RX drives nothing discrete. An axis the report does not carry is 0.
    const int axisIndex[3] = {0, 1, 3};
    for (int i : axisIndex) {
        const int at = o.axes + i;
        const int zone = (o.axes >= 1 && at < len) ? navZone(d[at]) : 0;
        key = (key << 3) | quint64(zone + 2);   // 0..4 fits in 3 bits
    }
    // Never 0 for a decodable report (zone + 2 is 2 at rest).
    return key;
}
