// Hold-to-repeat state for navigation actions. Moved out of InputEngine.cpp
// unchanged (aud3-s3); see NavRepeater.h for the contract.
#include "input/NavRepeater.h"

#include "input/BindingPattern.h"

#include <QTimer>

NavRepeater::NavRepeater(QObject* owner)
{
    // Built once and reused for whichever direction is currently held - only
    // one pad button is physically held at a time on a single d-pad/stick
    // face. No separate "initial delay" timer: start() starts the tick
    // immediately at 220 ms (which also serves as the tap-release guard), then
    // each tick accelerates toward the 70 ms floor.
    m_tick = new QTimer(owner);
    m_tick->setTimerType(Qt::PreciseTimer);
    m_tick->setInterval(220);
    QObject::connect(m_tick, &QTimer::timeout, owner, [this] { onTick(); });
}

void NavRepeater::onTick()
{
    // The emitter can stop or replace this repeat from inside the call
    // (closing the overlay runs stop(), which resets the member std::function
    // that is executing). Call a local copy, then leave the timer alone unless
    // the same repeat is still running.
    const auto emitter = m_emitter;
    const quint64 generation = m_generation;
    if (emitter)
        emitter(m_direction);
    if (generation != m_generation || !m_tick->isActive())
        return;
    // Accelerate: shrink the interval toward the floor.
    // 0.77 = 0.88^2 - twice the shrink-per-tick of the old 0.88, so the ramp
    // reaches its floor in half as many ticks (2x faster ramp).
    m_tick->setInterval(qMax(70, int(m_tick->interval() * 0.77)));
}

void NavRepeater::start(const QString& triggerCode, int direction,
                        std::function<void(int)> emitter,
                        const QString& routeGroup, const QString& routeProfile)
{
    // First, fire immediately so a quick tap still does one step. That step
    // can itself end navigation (closing the overlay runs stop()) or start
    // another repeat; either way this one must not be armed afterwards.
    const quint64 generation = m_generation;
    emitter(direction);
    if (generation != m_generation)
        return;
    // Record what we're now repeating - stop() clears it.
    m_trigger = triggerCode;
    // A chord trigger serializes both controls, but releases arrive one
    // control at a time: letting go of either part must end the repeat.
    const auto parsed = TriggerSpec::parse(triggerCode);
    m_controls = parsed.ok && parsed.trigger.isChord()
        ? parsed.trigger.controls : QStringList{triggerCode};
    // ...and which mapping route it belongs to: a cpo-p05 switch may only end
    // the repeat of the route whose table it actually replaced. A repeat
    // started outside a dispatch belongs to no route and is never scoped out.
    m_routeGroup = routeGroup;
    m_routeProfile = routeProfile;
    m_direction = direction;
    m_emitter = std::move(emitter);
    ++m_generation;
    // NO initial delay - kick off the accelerating tick immediately. The
    // first tick fires 220 ms after press, which doubles as the natural
    // "this was just a tap" guard: anything released before then is a
    // single step. After that, each tick accelerates toward the 70 ms floor.
    // If another direction was already repeating, this atomically replaces it.
    m_tick->stop();
    m_tick->setInterval(220);
    m_tick->start();
}

void NavRepeater::stopOnRelease(const QString& control)
{
    if (!control.isEmpty() && m_controls.contains(control))
        stop();
}

void NavRepeater::stop()
{
    m_tick->stop();
    m_trigger.clear();
    m_controls.clear();
    m_routeGroup.clear();
    m_routeProfile.clear();
    m_direction = 0;
    m_emitter = {};
    ++m_generation;
}
