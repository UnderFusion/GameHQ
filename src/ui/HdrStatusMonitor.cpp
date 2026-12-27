#include "ui/HdrStatusMonitor.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "core/MainThreadScope.h"
#include "input/PerfTrace.h"
#include "localization/NativeText.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include <utility>

HdrStatusMonitor::HdrStatusMonitor(ConfigManager* config, QObject* parent)
    : HdrStatusMonitor(config, {&capture::HdrCapabilities::query,
                                &capture::HdrCapabilities::refreshDisplayState}, parent)
{
}

HdrStatusMonitor::HdrStatusMonitor(ConfigManager* config, Probes probes, QObject* parent)
    : QObject(parent)
    , m_config(config)
    , m_probes(std::move(probes))
    , m_topologyTimer(new QTimer(this))
    , m_pollTimer(new QTimer(this))
{
    m_pool.setMaxThreadCount(1);
    m_pool.setObjectName(QStringLiteral("GameHQ HDR probe"));
    m_topologyTimer->setSingleShot(true);
    m_topologyTimer->setInterval(750);
    connect(m_topologyTimer, &QTimer::timeout, this, [this] { requestDisplayRefresh(true); });
    // Qt's screen topology signals do not fire when Windows' per-display HDR
    // toggle changes. Poll only the lightweight DXGI/DisplayConfig snapshot;
    // the slow HEVC encoder probe remains a startup/manual-refresh operation.
    m_pollTimer->setInterval(1000);
    m_pollTimer->setTimerType(Qt::CoarseTimer);
    connect(m_pollTimer, &QTimer::timeout, this, [this] { requestDisplayRefresh(false); });
    m_pollTimer->start();
}

HdrStatusMonitor::~HdrStatusMonitor()
{
    // A display-state refresh or full probe may still be running; its result
    // is dropped (the queued delivery checks a QPointer), but it must finish
    // first. Work that has not started yet is discarded.
    m_pollTimer->stop();
    m_topologyTimer->stop();
    m_pool.clear();
    if (!m_pool.waitForDone(5000))
        qWarning() << "HDR: probe still running at shutdown";
}

void HdrStatusMonitor::refresh()
{
    // The full probe activates an encoder MFT: startup and the Advanced
    // settings button only. It takes seconds on some machines, so it runs on
    // m_pool (aud3-p1). A click while one runs is coalesced into a single
    // follow-up probe that starts once the current result has been applied.
    m_topologyTimer->stop();
    if (m_fullProbeBusy) {
        m_fullProbePending = true;
        return;
    }
    startFullProbe();
}

void HdrStatusMonitor::startFullProbe()
{
    // A display refresh started before this probe is stale: its generation no
    // longer matches, so applyDisplayRefresh drops it.
    ++m_generation;
    m_fullProbeBusy = true;
    const bool experimentalHdrEnabled =
        m_config->value(ConfigKeys::InternalCaptureExperimentalHdr,
                        ConfigKeys::InternalCaptureExperimentalHdrDefault).toBool();
    const QPointer<HdrStatusMonitor> self(this);
    m_pool.start([self, query = m_probes.query, experimentalHdrEnabled] {
        const capture::HdrReport refreshed = query(experimentalHdrEnabled);
        QMetaObject::invokeMethod(QCoreApplication::instance(),
                                  [self, refreshed] {
                                      if (self)
                                          self->applyFullProbe(refreshed);
                                  }, Qt::QueuedConnection);
    });
}

void HdrStatusMonitor::applyFullProbe(const capture::HdrReport& refreshed)
{
    // Full probes run one at a time on a single-thread pool, so this result
    // is always newer than whatever m_report holds.
    m_fullProbeBusy = false;
    const bool displayChanged =
        m_probed && !capture::HdrCapabilities::sameDisplayState(m_report, refreshed);
    m_report = refreshed;
    m_probed = true;
    capture::HdrCapabilities::logReport(m_report);
    emit statusChanged();
    if (displayChanged)
        emit displayConfigurationChanged();

    if (m_fullProbePending) {
        m_fullProbePending = false;
        startFullProbe();
        return;
    }
    // Display refreshes asked for while the probe ran were held back; the
    // display may have changed after the probe enumerated it, so run one.
    if (m_refreshPending && !m_refreshBusy) {
        m_refreshPending = false;
        const bool topology = m_pendingTopology;
        m_pendingTopology = false;
        requestDisplayRefresh(topology);
    }
}

void HdrStatusMonitor::scheduleTopologyRefresh()
{
    m_topologyTimer->start();
}

// Windows' HDR toggle and topology: DXGI output enumeration only, which can
// take tens of milliseconds and more while a display reconfigures, so it runs
// on m_pool. The encoder answer is reused from the last full probe.
void HdrStatusMonitor::requestDisplayRefresh(bool topology)
{
    if (!m_probed)
        return;
    // While a full probe runs, a display refresh would start from the old
    // report and could carry its stale encoder answer back over the new one.
    // Hold it; applyFullProbe runs a single follow-up.
    if (m_refreshBusy || m_fullProbeBusy) {
        m_refreshPending = true;
        m_pendingTopology = m_pendingTopology || topology;
        return;
    }
    m_refreshBusy = true;
    const bool experimentalHdrEnabled =
        m_config->value(ConfigKeys::InternalCaptureExperimentalHdr,
                        ConfigKeys::InternalCaptureExperimentalHdrDefault).toBool();
    const capture::HdrReport previous = m_report;
    const quint64 generation = m_generation;
    const QPointer<HdrStatusMonitor> self(this);
    m_pool.start([self, refresh = m_probes.refreshDisplay, previous, experimentalHdrEnabled,
                  generation, topology] {
        const capture::HdrReport refreshed = refresh(previous, experimentalHdrEnabled);
        QMetaObject::invokeMethod(QCoreApplication::instance(),
                                  [self, refreshed, generation, topology] {
                                      if (self)
                                          self->applyDisplayRefresh(refreshed, generation, topology);
                                  }, Qt::QueuedConnection);
    });
}

void HdrStatusMonitor::applyDisplayRefresh(const capture::HdrReport& refreshed,
                                           quint64 generation, bool topology)
{
    const MainThreadScope scope("HDR status update");
    m_refreshBusy = false;
    QElapsedTimer applying;
    applying.start();
    if (generation == m_generation) {
        if (!capture::HdrCapabilities::sameDisplayState(m_report, refreshed)) {
            m_report = refreshed;
            capture::HdrCapabilities::logReport(m_report);
            emit statusChanged();
            emit displayConfigurationChanged();
        } else if (topology) {
            // Outputs may have been renamed or reordered without an HDR change.
            m_report = refreshed;
            emit statusChanged();
        }
    }
    PerfTrace::reportSlow(topology ? "HDR topology refresh apply" : "HDR poll apply",
                          applying.nsecsElapsed() / 1000, 20000);
    if (m_refreshPending) {
        m_refreshPending = false;
        const bool next = m_pendingTopology;
        m_pendingTopology = false;
        requestDisplayRefresh(next);
    }
}

bool HdrStatusMonitor::displayActive() const
{
    return m_report.anyHdrActive;
}

QString HdrStatusMonitor::state() const
{
    if (!m_probed)
        return QStringLiteral("not_checked");
    if (m_report.outputs.isEmpty())
        return QStringLiteral("no_displays");
    return m_report.anyHdrActive ? QStringLiteral("active") : QStringLiteral("inactive");
}

QString HdrStatusMonitor::statusText() const
{
    if (!m_probed) {
        //: HDR status before GameHQ has queried the graphics driver.
        //% "Not checked yet"
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.not_checked"),
                               "Not checked yet");
    }
    if (m_report.outputs.isEmpty()) {
        //: HDR status when the graphics driver reports no displays.
        //% "No displays reported by the graphics driver"
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.no_displays"),
                               "No displays reported by the graphics driver");
    }
    if (m_report.anyHdrActive) {
        //: HDR status when Windows HDR is active on at least one display.
        //% "Windows HDR is active"
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.active"),
                               "Windows HDR is active");
    }
    //: HDR status when Windows HDR is inactive on every display.
    //% "Windows HDR is inactive"
    return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.inactive"),
                           "Windows HDR is inactive");
}

QString HdrStatusMonitor::detailText() const
{
    if (!m_probed)
        //: HDR detail shown before the first graphics-driver query.
        //% "Check the current HDR state of every display."
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.detail.not_checked"),
                               "Check the current HDR state of every display.");
    return m_report.summaryLines().join(QLatin1Char('\n'));
}
