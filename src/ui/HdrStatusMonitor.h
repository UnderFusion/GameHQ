#pragma once
#include "capture/HdrCapabilities.h"

#include <QObject>
#include <QString>
#include <QThreadPool>

#include <functional>

class ConfigManager;
class QTimer;

// Windows' HDR state as the Advanced page shows it. HDR is a runtime toggle, so
// a cached answer goes stale silently: the display state is polled every
// second, and every probe runs on a one-thread pool. AppController forwards
// this to QML.
class HdrStatusMonitor : public QObject
{
    Q_OBJECT
public:
    // Run on the pool; replaceable so tests need no graphics driver.
    struct Probes
    {
        std::function<capture::HdrReport(bool experimentalHdr)> query;
        std::function<capture::HdrReport(const capture::HdrReport& previous,
                                         bool experimentalHdr)> refreshDisplay;
    };

    explicit HdrStatusMonitor(ConfigManager* config, QObject* parent = nullptr);
    HdrStatusMonitor(ConfigManager* config, Probes probes, QObject* parent = nullptr);
    ~HdrStatusMonitor() override;

    bool displayActive() const;
    // "not_checked" | "no_displays" | "active" | "inactive"
    QString state() const;
    QString statusText() const;
    QString detailText() const;

    // Re-probes display HDR state and encoder support, logs the full report and
    // updates the Advanced page. Called once at startup and from its Refresh
    // button. The probe activates an encoder MFT, so the result lands later on
    // the GUI thread; a request while one runs is folded into a single
    // follow-up probe.
    void refresh();
    // A display was added, removed or became primary. Coalesces the burst a
    // reconnect or HDR switch produces into one display-state refresh (t60: the
    // owner's log shows each event's full probe, encoder activation included,
    // adding up to a 9.8 s GUI stall).
    void scheduleTopologyRefresh();

signals:
    void statusChanged();
    // Emitted only after a previously-probed display changes HDR/topology state.
    void displayConfigurationChanged();

private:
    void requestDisplayRefresh(bool topology);
    void startFullProbe();
    void applyFullProbe(const capture::HdrReport& refreshed);
    void applyDisplayRefresh(const capture::HdrReport& refreshed, quint64 generation,
                             bool topology);

    ConfigManager* m_config;
    Probes m_probes;
    capture::HdrReport m_report;
    bool m_probed = false;
    // Display-state refreshes run one at a time on m_pool; a request while one
    // runs is folded into a single follow-up. A full probe bumps the generation
    // so an older background result is dropped, and display refreshes wait for
    // it (they would carry the old encoder answer back).
    QTimer* m_topologyTimer;
    QTimer* m_pollTimer;
    QThreadPool m_pool;
    bool m_fullProbeBusy = false;
    bool m_fullProbePending = false;
    bool m_refreshBusy = false;
    bool m_refreshPending = false;
    bool m_pendingTopology = false;
    quint64 m_generation = 0;
};
