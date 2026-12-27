#pragma once

#include <QHash>
#include <QSize>
#include <QString>
#include <QtGlobal>

#include <algorithm>

// Replay eligibility, kept apart from capture eligibility (#37).
//
// GameDetector::shouldCapture decides whether a window may be captured at all;
// screenshots need nothing more. A replay also needs a frame the H.264 encoder
// accepts. The taskbar (1920x48, encoded at 1280x32) is a fine screenshot
// target, but the reporter's AMD encoder refused it, and retrying it every
// capture tick replaced the replay of the window in use with a failure loop.
namespace ReplayEncodeLimits
{
// Smallest encoded width and height a replay is attempted at. Hardware H.264
// encoders have a minimum frame size; the reporter's AMD encoder refused
// 1280x32. Larger frames an encoder still refuses are caught by StartBackoff.
constexpr int kMinEncodeDimension = 64;

// Source scaled to fit inside the configured replay resolution, aspect kept,
// both sides even (H.264 needs even dimensions). Never upscales.
inline QSize fitInsideEven(QSize source, QSize limit)
{
    if (source.width() < 2 || source.height() < 2)
        return source;
    if (limit.width() < 2 || limit.height() < 2)
        return source;
    if (source.width() <= limit.width() && source.height() <= limit.height())
        return QSize(source.width() & ~1, source.height() & ~1);
    const double scale = std::min(double(limit.width()) / double(source.width()),
                                  double(limit.height()) / double(source.height()));
    const int w = std::max(2, int(source.width() * scale)) & ~1;
    const int h = std::max(2, int(source.height() * scale)) & ~1;
    return QSize(w, h);
}

inline bool encodable(QSize encodeSize)
{
    return encodeSize.width() >= kMinEncodeDimension && encodeSize.height() >= kMinEncodeDimension;
}

inline bool encodable(QSize source, QSize limit)
{
    return encodable(fitInsideEven(source, limit));
}

inline QString recorderStartFailure() { return QStringLiteral("Replay recorder could not start"); }
inline QString tooSmallFailure() { return QStringLiteral("Window is too small for replay recording"); }
// A save asked for while a failed recorder waits out its retry delay.
inline QString retryPendingFailure()
{
    return QStringLiteral("Replay recorder failed for this window and will retry shortly");
}

// Spaces out replay starts for a window whose recorder keeps failing. The key
// names one window instance at one size, so a resize retries at once. Starts
// are only delayed, never given up: a transient encoder failure still
// recovers, just not every 1.5 s.
class StartBackoff
{
public:
    static constexpr qint64 kFirstRetryMs = 30000;
    static constexpr qint64 kMaxRetryMs = 300000;
    // A recording that lasted this long proves the failure is over.
    static constexpr qint64 kStableMs = 60000;
    static constexpr int kMaxEntries = 32;

    bool blocked(const QString& key, qint64 nowMs) const
    {
        const auto it = m_entries.constFind(key);
        return it != m_entries.constEnd() && nowMs < it->retryAtMs;
    }

    // The key failed before and has not recorded long enough since.
    bool remembers(const QString& key, qint64 nowMs) const
    {
        const auto it = m_entries.constFind(key);
        return it != m_entries.constEnd()
            && (it->runningSinceMs < 0 || nowMs - it->runningSinceMs < kStableMs);
    }

    void failed(const QString& key, qint64 nowMs, qint64 firstRetryMs = kFirstRetryMs)
    {
        if (!remembers(key, nowMs))
            m_entries.remove(key);
        auto it = m_entries.find(key);
        if (it == m_entries.end()) {
            if (m_entries.size() >= kMaxEntries)
                m_entries.clear();
            m_entries.insert(key, {nowMs + firstRetryMs, firstRetryMs});
            return;
        }
        it->runningSinceMs = -1;
        // A failure reported while still blocked is the same start failing
        // again (two reports of one attempt): do not double the delay for it.
        if (nowMs < it->retryAtMs)
            return;
        it->delayMs = std::min(it->delayMs * 2, kMaxRetryMs);
        it->retryAtMs = nowMs + it->delayMs;
    }

    void succeeded(const QString& key) { m_entries.remove(key); }
    // Recording again, but maybe only until the same failure: no longer
    // blocked, and the next failure still waits longer than the last.
    void running(const QString& key, qint64 nowMs)
    {
        const auto it = m_entries.find(key);
        if (it == m_entries.end() || it->runningSinceMs >= 0)
            return;
        it->retryAtMs = 0;
        it->runningSinceMs = nowMs;
    }
    void clear() { m_entries.clear(); }
    bool isEmpty() const { return m_entries.isEmpty(); }

private:
    struct Entry {
        qint64 retryAtMs = 0;
        qint64 delayMs = 0;
        qint64 runningSinceMs = -1;
    };
    QHash<QString, Entry> m_entries;
};
} // namespace ReplayEncodeLimits
