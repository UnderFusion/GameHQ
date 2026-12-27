#pragma once

#include "capture/SegmentLease.h"

#include <QList>
#include <QString>
#include <functional>
#include <optional>

// Confined to the capture worker. A foreground ring can outlive its pipeline
// while the user is in another window. Export ownership is separate.
class ReplayCache
{
public:
    struct Window {
        void* hwnd;
        unsigned long pid;
        quint64 started;
    };

    explicit ReplayCache(QString root);
    bool safeProfile(const QString& path) const;
    // True when this ring was parked; known then lists the segments its last
    // recorder finalized.
    bool activate(const QString& path, Window window, FinalizedRing* known = nullptr);
    void deactivate(FinalizedRing segments = {});
    void reapClosedWindows();
    void retireParked();
    void sweep(bool urgent = false);
    bool checkSpace(const std::function<qint64()>& available);
    void setSpaceReserve(qint64 bytes) { m_reserve = qMax<qint64>(512LL << 20, bytes); }
    bool paused() const { return m_paused; }

    static QString lowSpaceReason()
    {
        return QStringLiteral("Replay recording paused because disk space is low");
    }

private:
    void cleanProfile(const QString& path, bool all);
    QString m_root;
    QString m_active;
    struct Ring {
        QString path;
        Window window;
        FinalizedRing segments;
    };
    std::optional<Ring> m_recording;
    QList<Ring> m_parked;
    qint64 m_reserve = 512LL << 20;
    bool m_paused = false;
};
