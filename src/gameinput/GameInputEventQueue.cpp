#include "gameinput/GameInputEventQueue.h"

#include <QMutexLocker>

#include <algorithm>

namespace ModernInput {

GameInputEventQueue::GameInputEventQueue(int normalCapacity, int emergencyReserve)
    : m_capacity(std::max(1, normalCapacity) + std::max(1, emergencyReserve))
{
}

bool GameInputEventQueue::push(GameInputEvent event)
{
    if (!accepting())
        return false;

    QMutexLocker lock(&m_mutex);
    if (!accepting())
        return false;

    event.sequence = m_nextSequence++;

    bool buttonEdge = false;
    if (event.kind == GameInputEventKind::Reading) {
        // The consumer acts on button changes only. A reading that leaves every
        // button bit unchanged (stick or trigger travel, at report rate) is
        // dropped here, on the callback thread, so it wakes neither the
        // dispatcher nor the GUI thread. Button transitions are lossless,
        // ordered edges.
        const auto last = m_lastButtons.constFind(event.deviceId);
        const bool buttonsChanged = last == m_lastButtons.cend()
            || last->standardButtons != event.standardButtons
            || last->buttonStates != event.buttonStates;
        if (!buttonsChanged)
            return true;
        // m_lastButtons is NOT advanced here: it may only describe button
        // state the consumer will actually receive. If this edge overflows
        // below and the baseline had already moved, the next identical
        // reading would look button-stable and be dropped, and the edge (e.g.
        // a release) would never reach the consumer.
        buttonEdge = true;
    } else if (event.kind == GameInputEventKind::DeviceAdded
               || event.kind == GameInputEventKind::DeviceRemoved
               || event.kind == GameInputEventKind::Sleep
               || event.kind == GameInputEventKind::Wake) {
        // The consumer forgets a device's state here, and ignores a reading
        // that trails a removal: the next reading must be an edge again.
        m_lastButtons.remove(event.deviceId);
    }

    if (m_events.size() < m_capacity) {
        if (buttonEdge) {
            m_lastButtons.insert(event.deviceId,
                                 {event.standardButtons, event.buttonStates});
        }
        m_events.enqueue(std::move(event));
    } else {
        noteOverflowLocked(event.deviceId);
    }

    m_available.wakeOne();
    return true;
}

GameInputEventBatch GameInputEventQueue::take()
{
    QMutexLocker lock(&m_mutex);
    return takeLocked();
}

GameInputEventBatch GameInputEventQueue::waitTake()
{
    QMutexLocker lock(&m_mutex);
    while (m_events.isEmpty() && !m_forceResync && accepting()) {
        m_available.wait(&m_mutex);
    }
    return takeLocked();
}

bool GameInputEventQueue::waitForDrainRequest()
{
    QMutexLocker lock(&m_mutex);
    while (accepting() && (m_drainRequested || (m_events.isEmpty() && !m_forceResync))) {
        m_available.wait(&m_mutex);
    }
    if (!accepting())
        return false;
    m_drainRequested = true;
    return true;
}

GameInputEventBatch GameInputEventQueue::takeForDrain()
{
    QMutexLocker lock(&m_mutex);
    // Events pushed while this drain was pending are taken here too; any
    // pushed after it see no outstanding drain and wake the waiter.
    m_drainRequested = false;
    return takeLocked();
}

void GameInputEventQueue::stopAccepting()
{
    m_accepting.store(false, std::memory_order_release);
    QMutexLocker lock(&m_mutex);
    m_available.wakeAll();
}

int GameInputEventQueue::pendingCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_events.size();
}

GameInputEventBatch GameInputEventQueue::takeLocked()
{
    GameInputEventBatch batch;
    batch.events.reserve(m_events.size() + m_uncertainDevices.size());
    while (!m_events.isEmpty())
        batch.events.push_back(m_events.dequeue());

    batch.forceResync = m_forceResync;
    batch.overflowCount = m_overflowCount;
    batch.uncertainDevices = QStringList(m_uncertainDevices.cbegin(),
                                         m_uncertainDevices.cend());
    batch.uncertainDevices.sort();
    if (batch.forceResync) {
        for (const QString& deviceId : batch.uncertainDevices) {
            GameInputEvent recovery;
            recovery.kind = GameInputEventKind::RecoveryRequired;
            recovery.sequence = m_nextSequence++;
            recovery.deviceId = deviceId;
            batch.events.push_back(std::move(recovery));
        }
    }

    m_forceResync = false;
    m_uncertainDevices.clear();
    return batch;
}

void GameInputEventQueue::noteOverflowLocked(const QString& deviceId)
{
    ++m_overflowCount;
    m_forceResync = true;
    m_uncertainDevices.insert(deviceId.isEmpty() ? QStringLiteral("*") : deviceId);
}

} // namespace ModernInput

