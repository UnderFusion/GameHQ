#pragma once

#include <QDateTime>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QString>

#include <atomic>

// What everything that decodes thumbnails has to agree on: which sources
// failed and have not changed since, and that decodes take turns while the
// game is being recorded. Shared by ThumbnailScheduler and CaptureScanner,
// whose decodes run on their own threads; every member is thread-safe.
class ThumbnailGate
{
public:
    static constexpr int kMaxRememberedFailures = 8192;

    // Identifies one state of a source: any change to the file changes it.
    static QString key(const QString& path, const QString& type, qint64 size,
                       const QDateTime& modified)
    {
        return type + QLatin1Char('|') + QString::number(size) + QLatin1Char('|')
            + QString::number(modified.toMSecsSinceEpoch()) + QLatin1Char('|') + path;
    }

    bool failed(const QString& key) const
    {
        QMutexLocker lock(&m_mutex);
        return m_failed.contains(key);
    }

    void rememberFailure(const QString& key)
    {
        QMutexLocker lock(&m_mutex);
        if (m_failed.size() >= kMaxRememberedFailures)
            m_failed.clear();   // bounded; a forgotten failure costs one more try
        m_failed.insert(key);
    }

    void setRecording(bool active) { m_recording = active; }

    // Runs a decode; while recording, only after the one before it finished.
    template <typename Decode>
    QString run(Decode decode)
    {
        if (!m_recording)
            return decode();
        QMutexLocker turn(&m_turn);
        return decode();
    }

    // run() with the failure memory applied: "" without decoding when this
    // state of the file already failed.
    template <typename Decode>
    QString runOnce(const QString& path, const QString& type, Decode decode)
    {
        const QString before = currentKey(path, type);
        if (failed(before))
            return {};
        const QString thumbnail = run(decode);
        // A file that vanished (drive gone) or changed meanwhile proves nothing.
        if (thumbnail.isEmpty() && QFileInfo::exists(path) && currentKey(path, type) == before)
            rememberFailure(before);
        return thumbnail;
    }

private:
    static QString currentKey(const QString& path, const QString& type)
    {
        const QFileInfo info(path);
        return key(path, type, info.size(), info.lastModified().toUTC());
    }

    mutable QMutex m_mutex;
    QSet<QString> m_failed;
    std::atomic_bool m_recording{false};
    QMutex m_turn;
};
