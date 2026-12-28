#pragma once

#include "capture/SegmentLease.h"

#include <QHash>
#include <QString>
#include <QStringList>

// The finalized segment files of one recording, oldest first: what a save can
// use, what is taken back after a re-arm, and what is deleted. Files a running
// export still leases are never removed. Knows nothing about encoding.
class SegmentRing
{
public:
    // Whether restore() deletes files past the stale age. Resuming the live
    // window keeps them.
    enum class StaleFiles { Remove, Keep };

    // An empty ring covering keepSegments nominal segments in cacheDir.
    void start(const QString& cacheDir, int keepSegments, int segmentSeconds);

    // Take back the segments an earlier recording left in the folder. Files
    // in known are recognised without opening them. Media Foundation must be
    // started: any other file is probed for real video.
    void restore(const FinalizedRing& known = {}, StaleFiles stale = StaleFiles::Remove);
    // Take back only what the previous recorder handed over.
    void adopt(const FinalizedRing& known);
    // A segment was closed with video in it. Trims the oldest ones.
    void append(const QString& path, qint64 duration100ns = 0);
    // The same without touching the disk: the caller knows the file's size and
    // removes expired() itself, then says which files are gone.
    void add(const QString& path, qint64 duration100ns, qint64 bytes);
    QStringList expired() const;
    void forget(const QStringList& removed);
    // Keep the newest window plus leased files.
    void trim();
    // Forget every segment and delete each file once nothing leases it.
    void removeAll();

    // Lease the newest window for a save.
    SegmentLease lease() const;
    // The segments still on disk as this process finalized them.
    FinalizedRing finalized() const;
    // Restored files are not trusted as finalized media until this recording
    // has closed a segment itself that is still inside the window.
    bool hasClosedMedia() const;

    const QString& cacheDir() const { return m_cacheDir; }
    const QStringList& segments() const { return m_segments; }
    int capacity() const { return m_keepSegments; }

private:
    friend class TestSegmentRecorder;
    friend class CaptureAcknowledgementTest;
    int windowCount() const;
    void dropDetailsOfGoneSegments();

    QString     m_cacheDir;
    QStringList m_segments;
    QHash<QString, qint64> m_finalizedSizes;
    QHash<QString, qint64> m_shortDurations;
    int         m_keepSegments = 12;         // ceil(lengthSeconds / segmentSeconds)
    int         m_segmentSeconds = 5;
    QString     m_lastClosedMediaPath;
    // Vets a segment found on disk before restore() admits it; null means
    // ReplayExporter::hasReadableVideoStarted (the recorder already holds the
    // MF ref). Tests with placeholder files swap it.
    bool (*m_segmentProbe)(const QString&) = nullptr;
};
