#include "capture/EncoderThread.h"
#include "core/ThreadName.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>

#include <QDebug>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>

namespace {

std::atomic<int> g_answerLimitMs{EncoderThread::kAnswerLimitMs};

// Keeps an object alive for a job that may start after its caller gave up.
template<typename Interface>
std::shared_ptr<Interface> hold(Interface* object)
{
    if (!object)
        return {};
    object->AddRef();
    return std::shared_ptr<Interface>(object, [](Interface* held) { held->Release(); });
}

void releaseAll(std::vector<IMFSample*>& samples)
{
    for (IMFSample* sample : samples)
        sample->Release();
    samples.clear();
}

} // namespace

struct EncoderThread::Shared {
    std::mutex mutex;
    std::condition_variable changed;
    std::function<void(Shared&)> job;
    bool busy = false;
    bool quit = false;

    // Whoever runs the job owns the rest; between jobs that is the caller.
    HwH264Encoder encoder;
    std::vector<IMFSample*> output;
    bool ok = false;
    QString why;
};

void EncoderThread::setAnswerLimitForTests(int ms)
{
    g_answerLimitMs.store(ms, std::memory_order_relaxed);
}

void EncoderThread::serve(std::shared_ptr<Shared> shared)
{
    nameCurrentThread(L"GameHQ encoder");
    // Short bursts between two frames; a busy game must not delay them.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // Its own reference: the recorder may be long gone when a lost driver call returns.
    const HRESULT mf = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    std::unique_lock<std::mutex> lock(shared->mutex);
    for (;;) {
        shared->changed.wait(lock, [&] { return shared->job || shared->quit; });
        if (!shared->job)
            break;
        std::function<void(Shared&)> job = std::exchange(shared->job, nullptr);
        lock.unlock();
        job(*shared);
        job = nullptr;
        lock.lock();
        shared->busy = false;
        shared->changed.notify_all();
    }
    lock.unlock();
    releaseAll(shared->output);
    shared->encoder.close();
    if (SUCCEEDED(mf))
        MFShutdown();
    if (SUCCEEDED(com))
        CoUninitialize();
}

bool EncoderThread::run(std::function<void(Shared&)> job, int limitMs)
{
    if (!m_thread.joinable())
        return false;
    using namespace std::chrono;
    constexpr milliseconds kSlice{100};
    std::unique_lock<std::mutex> lock(m_shared->mutex);
    m_shared->busy = true;
    m_shared->job = std::move(job);
    m_shared->changed.notify_all();
    // In slices, so that a PC that froze or slept as a whole does not count as
    // an encoder that had its time and did not answer.
    const int slices = std::max(1, int(milliseconds(limitMs) / kSlice));
    for (int slice = 0; slice < slices; ++slice) {
        if (m_shared->changed.wait_for(lock, kSlice, [this] { return !m_shared->busy; }))
            return true;
    }
    m_shared->quit = true;
    lock.unlock();
    m_thread.detach();
    m_lost = QStringLiteral("the graphics driver's encoder did not answer for %1 s")
                 .arg(slices * kSlice.count() / 1000.0, 0, 'f', 1);
    qCritical().noquote() << QStringLiteral("SegmentRecorder: %1, giving it up").arg(m_lost);
    return false;
}

bool EncoderThread::open(const HwH264Encoder::Settings& settings, QString* why,
                         ID3D11Device* captureDevice)
{
    close();
    m_lost.clear();
    m_shared = std::make_shared<Shared>();
    m_thread = std::thread(&EncoderThread::serve, m_shared);
    // Loading a driver's encoder takes far longer than using it.
    const bool answered = run([settings, device = hold(captureDevice)](Shared& shared) {
        shared.ok = shared.encoder.open(settings, &shared.why, device.get());
    }, 3 * g_answerLimitMs.load(std::memory_order_relaxed));
    if (answered && m_shared->ok)
        return true;
    if (why)
        *why = answered ? m_shared->why : m_lost;
    close();
    return false;
}

void EncoderThread::close()
{
    if (!m_thread.joinable())
        return;
    // Shutting an encoder down is a driver call like any other.
    if (!run([](Shared& shared) { shared.encoder.close(); },
             g_answerLimitMs.load(std::memory_order_relaxed)))
        return;
    {
        std::lock_guard<std::mutex> lock(m_shared->mutex);
        m_shared->quit = true;
    }
    m_shared->changed.notify_all();
    m_thread.join();
    m_shared.reset();
}

bool EncoderThread::encode(IMFSample* nv12, bool forceKeyframe, std::vector<IMFSample*>& out)
{
    if (!run([sample = hold(nv12), forceKeyframe](Shared& shared) {
            shared.ok = shared.encoder.encode(sample.get(), forceKeyframe);
            if (shared.ok) {
                shared.encoder.takeOutput(shared.output);
                shared.ok = !shared.encoder.failed();
            }
        }, g_answerLimitMs.load(std::memory_order_relaxed)))
        return false;
    out.insert(out.end(), m_shared->output.begin(), m_shared->output.end());
    m_shared->output.clear();
    return m_shared->ok;
}

bool EncoderThread::drain(std::vector<IMFSample*>& out, int timeoutMs)
{
    if (!run([timeoutMs](Shared& shared) {
            shared.ok = shared.encoder.drain(shared.output, timeoutMs);
        }, timeoutMs + g_answerLimitMs.load(std::memory_order_relaxed)))
        return false;
    out.insert(out.end(), m_shared->output.begin(), m_shared->output.end());
    m_shared->output.clear();
    return m_shared->ok;
}

HwH264Encoder* EncoderThread::encoder() const
{
    return m_thread.joinable() ? &m_shared->encoder : nullptr;
}

QString EncoderThread::failure() const
{
    if (!m_lost.isEmpty())
        return m_lost;
    const HwH264Encoder* open = encoder();
    return open ? open->failure() : QString();
}
