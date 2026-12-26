#include "input/WinMMDevice.h"
#include "input/ButtonEdges.h"
#include "core/ThreadName.h"

#include "input/PerfTrace.h"
#include "input/StickNav.h"
#include "input/SupportedPads.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QTimer>

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <chrono>

namespace {
// Sampling runs off the GUI thread, so it can afford a rate that catches a
// quick tap (Windows sleep granularity makes this ~10-16 ms in practice).
constexpr int kSampleMs = 8;
// While another backend serves the same pad this one only mirrors it; the XInput
// backend's poll rate is enough for that and keeps a mirrored press well inside
// the arbitration's duplicate window.
constexpr int kStandbySampleMs = 33;
// Changes queued while the owning thread is stalled; far more than any stall
// produces, bounded only so a wedged GUI cannot grow it forever.
constexpr size_t kMaxQueuedSamples = 512;
constexpr int kQuickRescanMs = 2000;
constexpr UINT kMaxSlots = 16;
// How long WinMM is left alone after an unplug or a device topology change.
// Every field crash hit the first WinMM call ~0.5 s after an unplug, while the
// stack was still tearing the old device down; three seconds covers that with
// a wide margin and still finds a newly arrived pad within one rescan tick.
constexpr int kQuietMs = 3000;

quint32 mapWinMMState(const JOYINFOEX& info, bool ds4Layout)
{
    quint32 s = WinMMDevice::mapDigitalButtons(info.dwButtons, ds4Layout);
    auto set = [&s](int btn) { s |= (1u << btn); };

    // Some drivers report "centered" as 0xFFFFFFFF instead of the 16-bit
    // JOY_POVCENTERED (0xFFFF) — treat anything outside 0..35999 as neutral.
    if (info.dwPOV < 36000) {
        if (info.dwPOV >= 31500 || info.dwPOV <= 4500) set(Gamepad::DpadUp);
        if (info.dwPOV >= 4500 && info.dwPOV <= 13500) set(Gamepad::DpadRight);
        if (info.dwPOV >= 13500 && info.dwPOV <= 22500) set(Gamepad::DpadDown);
        if (info.dwPOV >= 22500 && info.dwPOV <= 31500) set(Gamepad::DpadLeft);
    }

    // Unsigned 0..65535 axes centered mid-range, Y growing downward. No
    // hysteresis here (return zone == deadzone), matching how this backend has
    // always behaved. The right stick is deliberately NOT decoded here: which
    // of the Z/R/U/V axes it lands on is not standardized across generic pads,
    // and a wrong guess would turn a trigger into phantom scrolling.
    constexpr StickNav::AxisConfig kNav{ 32767, 16000, 16000, false };
    s |= StickNav::bits(kNav, static_cast<int>(info.dwXpos), static_cast<int>(info.dwYpos));

    return s;
}
} // namespace

// Sony DS4/DualSense DirectInput button order (also used by the virtual Sony
// pads DSX exposes):
//   0=Square 1=Cross 2=Circle 3=Triangle 4=L1 5=R1 6=L2 7=R2
//   8=Share 9=Options 10=L3 11=R3 12=PS 13=Touchpad
// Xbox-style DirectInput order:
//   0=A 1=B 2=X 3=Y 4=LB 5=RB 6=Back 7=Start 8=LThumb 9=RThumb
quint32 WinMMDevice::mapDigitalButtons(quint32 rawButtons, bool ds4Layout)
{
    quint32 s = 0;
    auto set = [&s](int btn) { s |= (1u << btn); };
    const quint32 b = rawButtons;

    if (ds4Layout) {
        // This is what makes Share-screenshot and PS-overlay work when the
        // pad is only reachable through WinMM.
        if (b & 0x0001) set(Gamepad::Square);
        if (b & 0x0002) set(Gamepad::Cross);
        if (b & 0x0004) set(Gamepad::Circle);
        if (b & 0x0008) set(Gamepad::Triangle);
        if (b & 0x0010) set(Gamepad::L1);
        if (b & 0x0020) set(Gamepad::R1);
        if (b & 0x0100) set(Gamepad::Share);
        if (b & 0x0200) set(Gamepad::Options);
        if (b & 0x1000) set(Gamepad::PS);
        // 6=L2 7=R2 10=L3 11=R3 all have canonical positions and MUST use
        // them: the Sony HID, GameInput and XInput views of the same pad
        // publish trigger_left/right and thumb_left/right, so emitting an
        // unnamed generic code here made one physical button resolve to a
        // different canonical control depending on which API delivered it.
        if (b & 0x0040) set(Gamepad::L2);
        if (b & 0x0080) set(Gamepad::R2);
        if (b & 0x0400) set(Gamepad::L3);
        if (b & 0x0800) set(Gamepad::R3);
        // 13=Touchpad click has no canonical position in any other provider,
        // so it stays a generic button — and keeps its historic index so an
        // existing binding to it survives this correction.
        if (b & 0x2000) set(Gamepad::GenericButtonBase + 4);
    } else {
        // Covers DSX virtual Xbox mode and generic DirectInput pads.
        if (b & 0x01) set(Gamepad::Cross);       // A
        if (b & 0x02) set(Gamepad::Circle);      // B
        if (b & 0x04) set(Gamepad::Square);      // X
        if (b & 0x08) set(Gamepad::Triangle);    // Y
        if (b & 0x10) set(Gamepad::L1);          // LB
        if (b & 0x20) set(Gamepad::R1);          // RB
        if (b & 0x40) set(Gamepad::Share);       // Back
        if (b & 0x80) set(Gamepad::Options);     // Start
        // Thumbstick clicks: canonical positions, same as every other backend.
        if (b & 0x100) set(Gamepad::L3);         // LThumb
        if (b & 0x200) set(Gamepad::R3);         // RThumb
    }
    return s;
}

WinMMDevice::WinMMDevice(QObject* parent)
    : Gamepad(parent)
    , m_rescanTimer(new QTimer(this))
    , m_rescanCadence(m_rescanTimer, kQuickRescanMs)
    , m_sampleMs(kSampleMs)
{
    connect(m_rescanTimer, &QTimer::timeout, this, [this] {
        m_rescanCadence.scanned();
        rescan();
    });
}

WinMMDevice::~WinMMDevice()
{
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_quit = true;
    }
    m_workerCv.notify_all();
    if (m_worker.joinable())
        m_worker.join();   // at most one WinMM call plus a scan
}

bool WinMMDevice::start()
{
    // Discovery is asynchronous, so the connect verdict lands one event-loop
    // turn later at the earliest; the safety-net timer runs until then and
    // applyScanResult() stops it on success.
    qInfo() << "Gamepad: WinMM scanning for joysticks in the background";
    if (!m_worker.joinable())
        m_worker = std::thread([this] { workerLoop(); });
    m_rescanTimer->start();
    rescan();
    return true;
}

ControlId::DeviceProfile WinMMDevice::profile() const
{
    if (!m_connected)
        return {};
    const QString model = QStringLiteral("%1:%2")
                              .arg(m_vendorId, 4, 16, QLatin1Char('0'))
                              .arg(m_productId, 4, 16, QLatin1Char('0'));
    const QString endpoint = QStringLiteral("winmm.slot%1").arg(m_activeId);
    return ControlId::DeviceProfile{
        QStringLiteral("WinMM joystick"),
        endpoint,
        m_ds4Layout ? ControlId::ControllerFamily::PlayStation : ControlId::ControllerFamily::Xbox,
        m_ds4Layout ? QStringLiteral("WinMM joystick (Sony layout)")
                    : QStringLiteral("WinMM joystick (Xbox layout)"),
        model,
        endpoint,
    };
}

void WinMMDevice::rescan()
{
    if (m_connected || m_scanInFlight)
        return;

    // The sweep asks the driver stack about up to 16 mostly absent devices —
    // measured at 161 ms on a real machine, far too slow for the GUI thread.
    // The safety-net timer and all state stay on this thread; only the
    // joyGetNumDevs/joyGetPosEx/joyGetDevCaps work runs on the worker.
    // joyConfigChanged() is deliberately never called: reloading the joystick
    // list in-process right after a pad was unplugged crashed GameHQ with heap
    // corruption inside WinMM/DirectInput (2026-09-30), and it broadcasts a
    // message to every top-level window, the game included. A pad that
    // changes transport is picked up by the Sony Raw Input backend instead.
    m_scanInFlight = true;
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_scanRequested = true;
    }
    m_workerCv.notify_all();
}

void WinMMDevice::setStandby(bool standby)
{
    m_sampleMs.store(standby ? kStandbySampleMs : kSampleMs, std::memory_order_relaxed);
}

void WinMMDevice::rescanAfterTopologyChange()
{
    m_rescanCadence.expectArrival();
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_quietUntil = std::max(m_quietUntil,
                                std::chrono::steady_clock::now() + std::chrono::milliseconds(kQuietMs));
    }
    rescan();   // deferred by the worker until the quiet period ends
}

void WinMMDevice::workerLoop()
{
    nameCurrentThread(L"GameHQ WinMM");
    using Clock = std::chrono::steady_clock;
    std::unique_lock<std::mutex> lock(m_workerMutex);
    UINT activeId = UINT_MAX;
    int capsFailures = 0;
    bool ds4 = false;
    bool first = true;
    quint32 last = 0;
    while (!m_quit) {
        if (m_workerGen != m_sampleGen) {
            m_workerGen = m_sampleGen;
            activeId = m_sampleId;
            ds4 = m_sampleDs4;
            first = true;
        }

        if (activeId != UINT_MAX) {
            const quint64 gen = m_workerGen;
            lock.unlock();
            JOYINFOEX info{};
            info.dwSize = sizeof(info);
            info.dwFlags = JOY_RETURNALL;
            QElapsedTimer call;
            call.start();
            const MMRESULT result = joyGetPosEx(activeId, &info);
            PerfTrace::reportSlow("WinMM joyGetPosEx poll", call.nsecsElapsed() / 1000);
            if (result == JOYERR_UNPLUGGED) {
                pushSample({result, 0, gen});
            } else if (result == JOYERR_NOERROR) {
                const quint32 state = mapWinMMState(info, ds4);
                if (first || state != last) {
                    // Safe to advance the baseline unconditionally: pushSample
                    // never drops a reading, it coalesces into the queue tail
                    // when full, so `state` is always what the GUI ends on.
                    pushSample({result, state, gen});
                    last = state;
                    first = false;
                }
            }   // other errors are transient: keep the slot, skip this sample
            lock.lock();
            if (result == JOYERR_UNPLUGGED) {
                // Never touch a vanished slot again, and leave the whole
                // stack alone while it finishes removing the device.
                activeId = UINT_MAX;
                capsFailures = 0;   // the next pad gets its own retries
                m_quietUntil = std::max(m_quietUntil,
                                        Clock::now() + std::chrono::milliseconds(kQuietMs));
                continue;
            }
            m_workerCv.wait_for(lock, std::chrono::milliseconds(sampleIntervalMs()),
                                [this, gen] { return m_quit || m_sampleGen != gen; });
            continue;
        }

        if (m_scanRequested) {
            if (Clock::now() < m_quietUntil) {
                const quint64 gen = m_sampleGen;
                m_workerCv.wait_until(lock, m_quietUntil,
                                      [this, gen] { return m_quit || m_sampleGen != gen; });
                continue;
            }
            m_scanRequested = false;
            lock.unlock();
            const ScanResult result = scanSlots(capsFailures);
            // Queued metacall onto the owning thread. The destructor joins
            // this thread, so `this` outlives the call; a metacall posted to
            // an object destroyed before delivery is discarded by Qt.
            QMetaObject::invokeMethod(
                this, [this, result] { applyScanResult(result); }, Qt::QueuedConnection);
            lock.lock();
            continue;
        }

        const quint64 gen = m_sampleGen;
        m_workerCv.wait(lock, [this, gen] { return m_quit || m_scanRequested || m_sampleGen != gen; });
    }
}

WinMMDevice::ScanResult WinMMDevice::scanSlots(int& capsFailures)
{
    ScanResult result;
    QElapsedTimer pass;
    pass.start();
    const UINT numDevs = joyGetNumDevs();
    for (UINT id = 0; id < numDevs && id < kMaxSlots; ++id) {
        JOYINFOEX info{};
        info.dwSize = sizeof(info);
        info.dwFlags = JOY_RETURNALL;

        if (joyGetPosEx(id, &info) != JOYERR_NOERROR)
            continue;

        // The button ORDER depends on the pad family: Sony pads (and DSX's
        // virtual Sony pads) put Share at button 8 and PS at button 12,
        // Xbox-style pads put Back/Start at 6/7. joyGetDevCaps exposes the
        // vendor/product id, so pick the mapping from that.
        JOYCAPSW caps{};
        if (joyGetDevCapsW(id, &caps, sizeof(caps)) == JOYERR_NOERROR) {
            result.mid = caps.wMid;
            result.pid = caps.wPid;
            capsFailures = 0;
        } else if (++capsFailures <= kCapsRetryScans) {
            // Without the ids the Sony/Xbox order is unknown: wait for a
            // later scan rather than guess now.
            break;
        } else {
            // A generic pad that never describes itself still has to work;
            // it gets the Xbox order, and the log says why.
            result.identityUnknown = true;
        }
        result.found = true;
        result.id = id;
        break;
    }
    result.elapsedUs = pass.nsecsElapsed() / 1000;
    return result;
}

void WinMMDevice::applyScanResult(const ScanResult& result)
{
    m_scanInFlight = false;
    // Off the GUI thread the sweep duration is diagnostic only — report it
    // when clearly pathological, not at the GUI-blocking threshold (a
    // joystick-less machine keeps sweeping and must not fill the log).
    PerfTrace::reportSlow("WinMM background device rescan", result.elapsedUs, 500000);
    if (m_connected || !result.found)
        return;

    // The WinMM view of an XInput pad is NOT filtered out here: VID:PID
    // names a model, not a physical endpoint, so suppressing on it could
    // hide a legacy-only pad that shares its model with an XInput one.
    // The mirrored event stream is harmless — backend arbitration drops
    // cross-backend presses inside the duplicate window at birth
    // (InputEngine::onControlPressed + heldPressSurvives).

    m_activeId = result.id;
    m_connected = true;
    m_prevButtons = 0;
    m_baselinePending = true;

    if (result.identityUnknown)
        qWarning() << "WinMM: slot" << result.id << "gives no vendor/product id after"
                   << kCapsRetryScans << "scans; using the Xbox button order";
    m_ds4Layout = SupportedPads::usesSonyButtonLayout(result.mid, result.pid);
    m_vendorId = result.mid;
    m_productId = result.pid;
    qInfo() << "Gamepad: WinMM joystick connected (JOYSTICKID" << (result.id + 1)
            << ") VID" << Qt::hex << result.mid << "PID" << result.pid << Qt::dec
            << (m_ds4Layout ? "— Sony button layout" : "— Xbox button layout");
    m_rescanTimer->stop();
    startSampler();
    emit connected(true);
}

void WinMMDevice::startSampler()
{
    stopSampler();
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_sampleId = m_activeId;
        m_sampleDs4 = m_ds4Layout;
        m_liveGen = ++m_sampleGen;
    }
    m_workerCv.notify_all();
}

void WinMMDevice::stopSampler()
{
    // Runs on the GUI thread. It used to wait, without a bound, until the
    // worker adopted the stop, which lasts as long as the worker's current
    // joyGetPosEx or a whole slot scan, and longer if WinMM stalls (aud3-p4).
    // Instead every reading carries the generation it was taken under and
    // drainSamples() applies only the live one, so a reading from the old slot
    // that the worker queues after this returns is dropped, never applied.
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_sampleId = UINT_MAX;
        m_liveGen = ++m_sampleGen;   // a stop generation: no sample carries it
    }
    m_workerCv.notify_all();
    std::lock_guard<std::mutex> lock(m_sampleMutex);
    m_samples.clear();
}

void WinMMDevice::pushSample(const Sample& sample)
{
    bool post = false;
    {
        std::lock_guard<std::mutex> lock(m_sampleMutex);
        enqueueSample(m_samples, sample, kMaxQueuedSamples);
        post = !m_drainPosted;
        m_drainPosted = true;
    }
    // One queued drain per batch. The destructor joins this thread first, so
    // `this` is alive here; a metacall to a destroyed object is discarded.
    if (post)
        QMetaObject::invokeMethod(this, [this] { drainSamples(); }, Qt::QueuedConnection);
}

void WinMMDevice::enqueueSample(std::vector<Sample>& queue, const Sample& sample,
                                size_t capacity)
{
    // The unplug must always reach the GUI (it releases everything held and
    // stops the sampler), and once the queue tail is an unplug nothing after
    // it is applied anyway, so both cases simply append.
    if (queue.size() < capacity || queue.empty() || sample.result == JOYERR_UNPLUGGED
        || queue.back().result == JOYERR_UNPLUGGED) {
        queue.push_back(sample);
        return;
    }
    // Full: replace the newest queued state. The GUI diffs each state
    // against the previous one, so ending on the latest state delivers every
    // control that is still changed (in particular a release) even though
    // a tap entirely inside the overflow window is lost.
    queue.back() = sample;
}

std::vector<WinMMDevice::Sample> WinMMDevice::samplesOfGeneration(
    const std::vector<Sample>& batch, quint64 gen)
{
    std::vector<Sample> live;
    live.reserve(batch.size());
    for (const Sample& sample : batch) {
        if (sample.gen == gen)
            live.push_back(sample);
    }
    return live;
}

void WinMMDevice::drainSamples()
{
    std::vector<Sample> batch;
    {
        std::lock_guard<std::mutex> lock(m_sampleMutex);
        batch.swap(m_samples);
        m_drainPosted = false;
    }
    // Readings from a sampler stopped since they were queued (including a
    // stale unplug, which must not disconnect a newer connection) are dropped.
    for (const Sample& sample : samplesOfGeneration(batch, m_liveGen)) {
        if (!m_connected)
            return;   // a stale batch from a previous connection
        if (sample.result == JOYERR_UNPLUGGED) {
            disconnectActive();
            return;
        }
        applyState(sample.state);
    }
}

void WinMMDevice::applyState(quint32 state)
{
    if (m_baselinePending) {
        m_baselinePending = false;
        m_prevButtons = state;
        if (state != 0)
            qInfo() << "Gamepad: WinMM joystick rests with controls active - treated as neutral"
                    << Qt::hex << state << Qt::dec;
        return;
    }
    emitEdges(state);
}

void WinMMDevice::disconnectActive()
{
    qInfo() << "Gamepad: WinMM joystick disconnected (JOYSTICKID" << (m_activeId + 1) << ")";
    // Release anything still held before announcing the disconnect, so no
    // button can stay logically stuck across an unplug. The interruption goes
    // first: these releases are ours, not the user's.
    emit inputInterrupted(profile().fingerprint);
    emitEdges(0);
    m_connected = false;
    m_activeId = UINT_MAX;
    stopSampler();
    m_rescanCadence.expectArrival();
    m_rescanTimer->start();
    emit connected(false);
}

void WinMMDevice::emitEdges(quint32 buttons)
{
    if (buttons == m_prevButtons)
        return;
    // Only a Sony-layout joystick has a real Share button; elsewhere the bit is Back.
    ButtonEdges::forEach(m_prevButtons, buttons,
                         m_ds4Layout ? ButtonEdges::ShareBit::Capture : ButtonEdges::ShareBit::ViewBack,
                         [this](const QString& control, bool pressed) {
        if (pressed)
            publishControlPressed(control);
        else
            publishControlReleased(control);
    });
    m_prevButtons = buttons;
}
