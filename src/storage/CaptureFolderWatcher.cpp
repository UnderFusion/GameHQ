#include "storage/CaptureFolderWatcher.h"
#include "core/ShutdownWait.h"
#include "storage/PathScope.h"

#include <QDebug>
#include <QDir>
#include <QHash>
#include <QTimer>
#include <QWinEventNotifier>

#include <algorithm>
#include <utility>

#include <windows.h>

struct CaptureFolderWatcher::Watch
{
    QString root;
    HANDLE directory = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    OVERLAPPED overlapped{};
    bool reading = false;
    QWinEventNotifier* notifier = nullptr;
    // The largest buffer a network share accepts.
    alignas(DWORD) char names[64 * 1024];

    static std::shared_ptr<Watch> open(const QString& root)
    {
        auto watch = std::make_shared<Watch>();
        watch->root = root;
        const std::wstring native = QDir::toNativeSeparators(root).toStdWString();
        watch->directory = CreateFileW(native.c_str(), FILE_LIST_DIRECTORY,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING,
                                       FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (watch->directory == INVALID_HANDLE_VALUE)
            return {};
        watch->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        return watch->event && watch->read() ? watch : nullptr;
    }

    ~Watch()
    {
        if (notifier) {
            notifier->setEnabled(false);
            notifier->deleteLater();   // may be the sender we are called from
        }
        if (reading) {
            // The system writes into names until the request has ended.
            DWORD bytes = 0;
            CancelIoEx(directory, &overlapped);
            GetOverlappedResult(directory, &overlapped, &bytes, TRUE);
        }
        if (event)
            CloseHandle(event);
        if (directory != INVALID_HANDLE_VALUE)
            CloseHandle(directory);
    }

    bool read()
    {
        overlapped = {};
        overlapped.hEvent = event;
        reading = ReadDirectoryChangesW(directory, names, sizeof(names), TRUE,
                                        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                                        nullptr, &overlapped, nullptr);
        return reading;
    }

    // The changed paths of a finished read; the root itself when the system
    // could not list them all.
    QStringList changedPaths(DWORD bytes) const
    {
        QStringList paths;
        for (DWORD at = 0; bytes > 0;) {
            const auto* entry = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(names + at);
            const QString name = QString::fromWCharArray(entry->FileName,
                                                         entry->FileNameLength / sizeof(wchar_t));
            if (name.contains(QLatin1Char('~')))
                return { root };   // possibly a short name, which no library row uses
            paths.append(QDir::cleanPath(root + QLatin1Char('/') + QDir::fromNativeSeparators(name)));
            if (!entry->NextEntryOffset)
                return paths;
            at += entry->NextEntryOffset;
        }
        return { root };
    }
};

CaptureFolderWatcher::CaptureFolderWatcher(QObject* parent)
    : QObject(parent)
    , m_debounce(new QTimer(this))
    , m_recheckTimer(new QTimer(this))
    , m_retryTimer(new QTimer(this))
    , m_scanTimer(new QTimer(this))
{
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(kDebounceMs);
    connect(m_debounce, &QTimer::timeout, this, &CaptureFolderWatcher::flush);
    m_recheckTimer->setSingleShot(true);
    connect(m_recheckTimer, &QTimer::timeout, this, [this] {
        m_pending.unite(m_recheck);
        m_recheck.clear();
        flush();
    });
    m_retryTimer->setSingleShot(true);
    connect(m_retryTimer, &QTimer::timeout, this, &CaptureFolderWatcher::openUnwatched);
    m_scanTimer->setSingleShot(true);
    connect(m_scanTimer, &QTimer::timeout, this, [this] {
        // The scan can now get ahead of a slow open. Treat it as a reconnect.
        for (auto& entry : m_unwatched)
            entry.absent = true;
        emit scanReady();
    });
    // Several workers, so one stalled share does not hold up the other roots.
    // They stay: Windows cancels a thread's pending reads when it exits.
    m_pool.setMaxThreadCount(4);
    m_pool.setObjectName(QStringLiteral("GameHQ folder watch"));
    m_pool.setExpiryTimeout(-1);
}

CaptureFolderWatcher::~CaptureFolderWatcher()
{
    m_pool.clear();
    ShutdownWait::untilDone("capture folder watch", [this](int ms) { return m_pool.waitForDone(ms); });
}

void CaptureFolderWatcher::setRoots(const QStringList& roots)
{
    m_roots.clear();
    for (const QString& root : roots) {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(root));
        if (!clean.isEmpty() && !m_roots.contains(clean, Qt::CaseInsensitive))
            m_roots.append(clean);
    }
    m_watches.removeIf([this](const std::shared_ptr<Watch>& watch) {
        return !m_roots.contains(watch->root, Qt::CaseInsensitive);
    });

    const QStringList watched = this->roots();
    const QVector<Unwatched> before = std::exchange(m_unwatched, {});
    for (const QString& root : std::as_const(m_roots)) {
        if (watched.contains(root, Qt::CaseInsensitive))
            continue;
        const auto known = std::find_if(before.cbegin(), before.cend(), [&](const Unwatched& entry) {
            return entry.root.compare(root, Qt::CaseInsensitive) == 0;
        });
        m_unwatched.append(known != before.cend() ? *known : Unwatched{ root });
    }
    m_retryDelayMs = kFirstRetryMs;
    m_retryTimer->stop();
    openUnwatched();
}

void CaptureFolderWatcher::requestScan()
{
    if (!m_scanTimer->isActive())
        m_scanTimer->start(250);
    checkScanReady();
}

void CaptureFolderWatcher::checkScanReady()
{
    if (!m_scanTimer->isActive()
        || std::any_of(m_unwatched.cbegin(), m_unwatched.cend(), [](const Unwatched& entry) {
            return !entry.absent;
        }))
        return;
    m_scanTimer->stop();
    emit scanReady();
}

QStringList CaptureFolderWatcher::roots() const
{
    QStringList out;
    for (const auto& watch : m_watches)
        out.append(watch->root);
    return out;
}

void CaptureFolderWatcher::recheckLater(const QStringList& paths, int delayMs)
{
    for (const QString& path : paths)
        m_recheck.insert(path);
    if (!m_recheckTimer->isActive())
        m_recheckTimer->start(delayMs);
}

void CaptureFolderWatcher::openUnwatched()
{
    for (Unwatched& entry : m_unwatched) {
        if (entry.opening)
            continue;   // still stalled; its result schedules the next attempt
        entry.opening = true;
        m_pool.start([this, root = entry.root] {
            // Transfer ownership to the event. The worker must not be the
            // last owner after a GUI-thread notifier has been attached.
            QMetaObject::invokeMethod(this, [this, root, watch = Watch::open(root)] { opened(root, watch); },
                                      Qt::QueuedConnection);
        });
    }
}

void CaptureFolderWatcher::opened(const QString& root, const std::shared_ptr<Watch>& watch)
{
    const auto entry = std::find_if(m_unwatched.begin(), m_unwatched.end(), [&](const Unwatched& e) {
        return e.root.compare(root, Qt::CaseInsensitive) == 0;
    });
    if (entry == m_unwatched.end())
        return;   // no longer a capture root, or watched meanwhile
    if (!watch) {
        if (!entry->absent)
            qInfo() << "Library watch:" << root << "is not available, waiting for it";
        entry->opening = false;
        entry->absent = true;
        if (!m_retryTimer->isActive()) {
            m_retryTimer->start(m_retryDelayMs);
            m_retryDelayMs = qMin(m_retryDelayMs * 2, kMaxRetryMs);
        }
        checkScanReady();
        return;
    }

    if (entry->absent) {
        m_pending.insert(root);   // whatever it holds was not seen arriving
        if (!m_debounce->isActive())
            m_debounce->start();
    }
    m_unwatched.erase(entry);
    m_watches.append(watch);
    watch->notifier = new QWinEventNotifier(watch->event, this);
    connect(watch->notifier, &QWinEventNotifier::activated, this,
            [this, weak = std::weak_ptr<Watch>(watch)] {
                if (const auto signalled = weak.lock())
                    onSignalled(signalled);
            });
    qInfo() << "Library watch: watching" << root;
    checkScanReady();
}

void CaptureFolderWatcher::onSignalled(const std::shared_ptr<Watch>& watch)
{
    DWORD bytes = 0;
    DWORD error = GetOverlappedResult(watch->directory, &watch->overlapped, &bytes, FALSE)
        ? ERROR_SUCCESS : GetLastError();
    if (error == ERROR_IO_INCOMPLETE)
        return;
    watch->reading = false;
    if (error == ERROR_NOTIFY_ENUM_DIR) {
        error = ERROR_SUCCESS;   // too many changes to list; the watch itself is fine
        bytes = 0;
    }
    if (error == ERROR_SUCCESS) {
        for (const QString& path : watch->changedPaths(bytes))
            m_pending.insert(path);
        if (!watch->read())
            error = GetLastError();
    }
    if (error != ERROR_SUCCESS) {
        qWarning() << "Library watch: lost" << watch->root << "error" << error;
        m_pending.insert(watch->root);
        m_unwatched.append({ watch->root, false, true });
        m_watches.removeOne(watch);
        m_retryDelayMs = kFirstRetryMs;
        m_retryTimer->start(m_retryDelayMs);
    }
    // Keep a deadline even while files arrive continuously.
    if (!m_debounce->isActive())
        m_debounce->start();
}

void CaptureFolderWatcher::flush()
{
    if (m_pending.isEmpty())
        return;
    const QSet<QString> pending = std::exchange(m_pending, {});
    QHash<QString, QStringList> byRoot;
    for (const QString& path : pending) {
        // A changed folder covers everything below it.
        bool covered = false;
        for (qsizetype slash = path.lastIndexOf(QLatin1Char('/')); slash > 0 && !covered;
             slash = path.lastIndexOf(QLatin1Char('/'), slash - 1)) {
            covered = pending.contains(path.left(slash))
                || (slash + 1 < path.size() && pending.contains(path.left(slash + 1)));
        }
        if (covered)
            continue;
        const auto root = std::find_if(m_roots.cbegin(), m_roots.cend(), [&](const QString& r) {
            return PathScope::contains(r, path);
        });
        if (root != m_roots.cend())
            byRoot[*root].append(path);
    }
    QStringList paths;
    for (auto it = byRoot.cbegin(); it != byRoot.cend(); ++it)
        paths.append(it->size() > kMaxPathsPerRoot ? QStringList{ it.key() } : it.value());
    if (!paths.isEmpty())
        emit pathsChanged(paths);
}
