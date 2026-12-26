#include "telegram/TdJsonTransport.h"

#include <QByteArrayList>
#include <QDebug>
#include <QJsonDocument>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>

#include <mutex>

namespace telegram
{

// What the receive thread may touch. It never sees the transport itself
// except through `target`, read under `mutex`; stop() clears it under the
// same mutex, so once stop() returns the thread can no longer reach a
// transport that is about to be destroyed — however late td_receive returns.
struct TdJsonTransport::WorkerState
{
    std::atomic_bool running{ true };
    QMutex mutex;
    TdJsonTransport* target = nullptr;
    // Guarded by `mutex`. 0 until the worker has created the TDLib client;
    // requests sent before that wait in `queued` (see start()).
    int clientId = 0;
    QByteArrayList queued;
};

namespace
{
// td_receive is process-wide: it returns the objects of every client, and
// TDLib forbids calling it from two threads at once. stop() no longer waits
// for the worker (that held the GUI thread for up to a whole receive timeout,
// or 3 s when TDLib was slow), so a worker that is still inside its last
// receive could otherwise overlap the next transport's worker and swallow
// that client's first updates. Each worker holds this gate for its whole
// life and creates its client only once it owns the gate, so receives never
// overlap and no new client exists while an old worker can still receive.
// Heap-allocated and never freed: a worker may outlive static destruction at
// process exit, and must not find the mutex destroyed under it.
std::mutex& receiveGate()
{
    static std::mutex* gate = new std::mutex;
    return *gate;
}
} // namespace

TdJsonTransport::TdJsonTransport(TdRuntime* runtime, QObject* parent)
    : TdTransport(parent)
    , m_runtime(runtime)
{
}

TdJsonTransport::TdJsonTransport(const TdJsonApi& api, QObject* parent)
    : TdTransport(parent)
    , m_injectedApi(api)
{
}

TdJsonTransport::~TdJsonTransport()
{
    stop();
}

const TdJsonApi* TdJsonTransport::readyApi() const
{
    if (m_injectedApi.isValid())
        return &m_injectedApi;
    if (m_runtime && m_runtime->isReady())
        return &m_runtime->api();
    return nullptr;
}

bool TdJsonTransport::start()
{
    const TdJsonApi* api = readyApi();
    if (m_state || !api)
        return false;
    const TdJsonApi calls = *api;

    auto state = std::make_shared<WorkerState>();
    state->target = this;
    m_state = state;
    m_thread = QThread::create([state, calls] {
        // Wait for any previous worker to leave td_receive (receiveGate()).
        // The GUI thread never waits here; requests sent meanwhile queue up.
        std::lock_guard<std::mutex> gate(receiveGate());
        if (!state->running.load())
            return;   // stopped before it ever got the gate
        {
            QMutexLocker lock(&state->mutex);
            state->clientId = calls.createClientId();
            // The first send makes TDLib start emitting updates for this
            // client; then whatever the owner sent before the client existed.
            calls.send(state->clientId, "{\"@type\":\"getOption\",\"name\":\"version\"}");
            for (const QByteArray& request : std::as_const(state->queued))
                calls.send(state->clientId, request.constData());
            state->queued.clear();
        }
        while (state->running.load()) {
            const char* raw = calls.receive(0.5);
            // Stopped while this receive was in flight: leave without parsing,
            // the owner may already be gone (even the whole process exiting).
            if (!state->running.load())
                break;
            if (!raw)
                continue;
            const QJsonObject object = QJsonDocument::fromJson(QByteArray(raw)).object();
            if (object.isEmpty())
                continue;
            QMutexLocker lock(&state->mutex);
            TdJsonTransport* target = state->target;
            if (!target)
                break;   // stopped while this receive was in flight
            // The transport is the context object: if it is destroyed before
            // the event is delivered, Qt drops the event with it.
            QMetaObject::invokeMethod(target, [target, object] {
                emit target->received(object);
            }, Qt::QueuedConnection);
        }
    });
    m_thread->setObjectName(QStringLiteral("GameHQ Telegram"));
    m_thread->start();
    return true;
}

void TdJsonTransport::send(const QJsonObject& request)
{
    const TdJsonApi* api = readyApi();
    if (!m_state || !api)
        return;
    const QByteArray bytes = QJsonDocument(request).toJson(QJsonDocument::Compact);
    QMutexLocker lock(&m_state->mutex);
    if (m_state->clientId == 0) {
        m_state->queued.append(bytes);   // the worker sends it once the client exists
        return;
    }
    api->send(m_state->clientId, bytes.constData());   // td_send never blocks
}

void TdJsonTransport::stop()
{
    if (!m_state)
        return;
    m_state->running = false;
    {
        QMutexLocker lock(&m_state->mutex);
        m_state->target = nullptr;
    }
    m_state.reset();   // the thread keeps its own reference while it runs

    QThread* thread = m_thread;
    m_thread = nullptr;
    if (!thread)
        return;
    // Never wait on the owner (GUI) thread: the worker leaves after its
    // current receive (at most 0.5 s, longer only if TDLib stalls), no longer
    // references this transport, and receiveGate() keeps the next client's
    // worker from overlapping it. Deleting a running QThread aborts the
    // process, so the thread deletes itself once it has finished.
    // Connect before checking: a thread that finished between the check and
    // the connect would otherwise never be deleted. If it has finished by
    // now, delete it here; that also drops a deleteLater it may have queued.
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    if (thread->isFinished())
        delete thread;
}

} // namespace telegram
