// AppController: HDR display status.
#include "ui/AppController.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "localization/NativeText.h"

#include "input/PerfTrace.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include <utility>

void AppController::refreshHdrStatus()
{
    // The full probe activates an encoder MFT: startup and the Advanced
    // settings button only. It takes seconds on some machines, so it runs on
    // m_hdrPool (aud3-p1). A click while one runs is coalesced into a single
    // follow-up probe that starts once the current result has been applied.
    m_hdrTopologyTimer->stop();
    if (m_hdrFullProbeBusy) {
        m_hdrFullProbePending = true;
        return;
    }
    startHdrFullProbe();
}

void AppController::startHdrFullProbe()
{
    // A display refresh started before this probe is stale: its generation no
    // longer matches, so applyHdrDisplayRefresh drops it.
    ++m_hdrGeneration;
    m_hdrFullProbeBusy = true;
    const bool experimentalHdrEnabled =
        m_config->value(ConfigKeys::InternalCaptureExperimentalHdr,
                        ConfigKeys::InternalCaptureExperimentalHdrDefault).toBool();
    const QPointer<AppController> self(this);
    m_hdrPool->start([self, experimentalHdrEnabled] {
        const capture::HdrReport refreshed =
            capture::HdrCapabilities::query(experimentalHdrEnabled);
        QMetaObject::invokeMethod(QCoreApplication::instance(),
                                  [self, refreshed] {
                                      if (self)
                                          self->applyHdrFullProbe(refreshed);
                                  }, Qt::QueuedConnection);
    });
}

void AppController::applyHdrFullProbe(const capture::HdrReport& refreshed)
{
    // Full probes run one at a time on a single-thread pool, so this result
    // is always newer than whatever m_hdr holds.
    m_hdrFullProbeBusy = false;
    const bool displayChanged =
        m_hdrProbed && !capture::HdrCapabilities::sameDisplayState(m_hdr, refreshed);
    m_hdr = refreshed;
    m_hdrProbed = true;
    capture::HdrCapabilities::logReport(m_hdr);
    emit hdrStatusChanged();
    if (displayChanged)
        emit hdrDisplayConfigurationChanged();

    if (m_hdrFullProbePending) {
        m_hdrFullProbePending = false;
        startHdrFullProbe();
        return;
    }
    // Display refreshes asked for while the probe ran were held back; the
    // display may have changed after the probe enumerated it, so run one.
    if (m_hdrRefreshPending && !m_hdrRefreshBusy) {
        m_hdrRefreshPending = false;
        const bool topology = m_hdrPendingTopology;
        m_hdrPendingTopology = false;
        requestHdrDisplayRefresh(topology);
    }
}

void AppController::scheduleHdrTopologyRefresh()
{
    m_hdrTopologyTimer->start();
}

void AppController::pollHdrStatus()
{
    requestHdrDisplayRefresh(false);
}

// Windows' HDR toggle and topology: DXGI output enumeration only, which can
// take tens of milliseconds and more while a display reconfigures, so it runs
// on m_hdrPool. The encoder answer is reused from the last full probe.
void AppController::requestHdrDisplayRefresh(bool topology)
{
    if (!m_hdrProbed)
        return;
    // While a full probe runs, a display refresh would start from the old
    // report and could carry its stale encoder answer back over the new one.
    // Hold it; applyHdrFullProbe runs a single follow-up.
    if (m_hdrRefreshBusy || m_hdrFullProbeBusy) {
        m_hdrRefreshPending = true;
        m_hdrPendingTopology = m_hdrPendingTopology || topology;
        return;
    }
    m_hdrRefreshBusy = true;
    const bool experimentalHdrEnabled =
        m_config->value(ConfigKeys::InternalCaptureExperimentalHdr,
                        ConfigKeys::InternalCaptureExperimentalHdrDefault).toBool();
    const capture::HdrReport previous = m_hdr;
    const quint64 generation = m_hdrGeneration;
    const QPointer<AppController> self(this);
    m_hdrPool->start([self, previous, experimentalHdrEnabled, generation, topology] {
        const capture::HdrReport refreshed =
            capture::HdrCapabilities::refreshDisplayState(previous, experimentalHdrEnabled);
        QMetaObject::invokeMethod(QCoreApplication::instance(),
                                  [self, refreshed, generation, topology] {
                                      if (self)
                                          self->applyHdrDisplayRefresh(refreshed, generation, topology);
                                  }, Qt::QueuedConnection);
    });
}

void AppController::applyHdrDisplayRefresh(const capture::HdrReport& refreshed,
                                           quint64 generation, bool topology)
{
    m_hdrRefreshBusy = false;
    QElapsedTimer applying;
    applying.start();
    if (generation == m_hdrGeneration) {
        if (!capture::HdrCapabilities::sameDisplayState(m_hdr, refreshed)) {
            m_hdr = refreshed;
            capture::HdrCapabilities::logReport(m_hdr);
            emit hdrStatusChanged();
            emit hdrDisplayConfigurationChanged();
        } else if (topology) {
            // Outputs may have been renamed or reordered without an HDR change.
            m_hdr = refreshed;
            emit hdrStatusChanged();
        }
    }
    PerfTrace::reportSlow(topology ? "HDR topology refresh apply" : "HDR poll apply",
                          applying.nsecsElapsed() / 1000, 20000);
    if (m_hdrRefreshPending) {
        m_hdrRefreshPending = false;
        const bool next = m_hdrPendingTopology;
        m_hdrPendingTopology = false;
        requestHdrDisplayRefresh(next);
    }
}

bool AppController::hdrDisplayActive() const
{
    return m_hdr.anyHdrActive;
}

QString AppController::hdrStatusText() const
{
    if (!m_hdrProbed) {
        //: HDR status before GameHQ has queried the graphics driver.
        //% "Not checked yet"
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.not_checked"),
                               "Not checked yet");
    }
    if (m_hdr.outputs.isEmpty()) {
        //: HDR status when the graphics driver reports no displays.
        //% "No displays reported by the graphics driver"
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.status.no_displays"),
                               "No displays reported by the graphics driver");
    }
    if (m_hdr.anyHdrActive) {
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

QString AppController::hdrDetailText() const
{
    if (!m_hdrProbed)
        //: HDR detail shown before the first graphics-driver query.
        //% "Check the current HDR state of every display."
        return NativeText::get(QT_TRID_NOOP("gamehq.hdr.detail.not_checked"),
                               "Check the current HDR state of every display.");
    return m_hdr.summaryLines().join(QLatin1Char('\n'));
}
