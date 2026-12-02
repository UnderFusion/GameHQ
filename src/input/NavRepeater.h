#pragma once
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <functional>

class QObject;
class QTimer;

// Hold-to-repeat for navigation actions (D-pad, L1/R1, zoom, scroll, seek).
// The pad only delivers press edges to QML, so the repeat lives in the input
// engine: the emitter fires once on start(), then - if the trigger stays
// held - again 220 ms later (no initial delay), then accelerating until
// release. Same feel as keyboard auto-repeat.
//   startInterval: 220 ms between the first auto-repeats (also the
//                  tap-release guard - release before this fires once)
//   acceleration: each tick multiplies the interval by 0.77 (= 0.88^2,
//                 2x the shrink-per-tick of the original 0.88)
//   minInterval: floor at 70 ms (~14 steps/sec)
//
// Re-entrancy (aud3-f5): the emitter may stop or replace the repeat from
// inside its own call (closing the overlay runs stop()). Every start/stop
// bumps a generation; start() and the tick compare it after calling the
// emitter and leave the new state alone when it moved.
//
// Not a QObject: the tick timer is parented to the owner passed in, exactly
// as when this state lived directly in InputEngine.
class NavRepeater
{
public:
    explicit NavRepeater(QObject* owner);
    NavRepeater(const NavRepeater&) = delete;
    NavRepeater& operator=(const NavRepeater&) = delete;

    // Fires `emitter(direction)` immediately, then repeats while held. The
    // route (device group + canonical logical profile) is the mapping route the
    // repeat belongs to; empty for a repeat started outside a dispatch.
    void start(const QString& triggerCode, int direction, std::function<void(int)> emitter,
               const QString& routeGroup, const QString& routeProfile);
    void stop();
    // Ends the repeat when `control` is any part of the repeating trigger.
    void stopOnRelease(const QString& control);

    bool isRepeating() const { return !m_trigger.isEmpty(); }
    const QString& trigger() const { return m_trigger; }
    const QString& routeGroup() const { return m_routeGroup; }
    const QString& routeProfile() const { return m_routeProfile; }
    bool hasEmitter() const { return bool(m_emitter); }
    // The accelerating tick timer (read by tests).
    QTimer* tick() const { return m_tick; }

private:
    void onTick();

    QTimer* m_tick = nullptr;        // accelerating repeat timer, child of the owner
    QString m_trigger;               // trigger code currently repeating
    QStringList m_controls;          // its controls (both parts of a chord)
    // The mapping route the running repeat started from. A cpo-p05 switch ends
    // a repeat whose own table was replaced and leaves a repeat belonging to
    // any other route ticking: the repeat is a press of one table, not of the
    // runtime.
    QString m_routeGroup;
    QString m_routeProfile;
    int m_direction = 0;
    std::function<void(int)> m_emitter;
    // Bumped by every start/stop: a tick whose emitter restarted or ended the
    // repeat (e.g. an overlay close) must not touch the new state afterwards.
    quint64 m_generation = 0;
};
