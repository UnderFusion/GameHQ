#include "games/SteamAppLookup.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QThreadPool>

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace
{
struct SteamPath
{
    QString steamappsDir;
    QString installDir;
    bool isValid() const { return !installDir.isEmpty(); }
};

SteamPath steamPathOf(const QString& executablePath)
{
    if (executablePath.isEmpty())
        return {};
    const QString unix = QDir::fromNativeSeparators(executablePath);
    const int commonIdx = unix.indexOf(QStringLiteral("/steamapps/common/"),
                                       0, Qt::CaseInsensitive);
    if (commonIdx < 0)
        return {};
    const QString afterCommon = unix.mid(commonIdx + int(qstrlen("/steamapps/common/")));
    return { unix.left(commonIdx) + QStringLiteral("/steamapps"),
             afterCommon.section(QLatin1Char('/'), 0, 0) };
}

// Calls `visit(appId, installDir, name)` for each readable manifest of the
// library, in directory order, until it returns false.
template <typename Visit>
void forEachManifest(const QString& steamappsDir, Visit visit)
{
    static const QRegularExpression reFile(QStringLiteral("^appmanifest_(\\d+)\\.acf$"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression reInstall(
        QStringLiteral("\"installdir\"\\s*\"([^\"]*)\""));
    static const QRegularExpression reName(
        QStringLiteral("\"name\"\\s*\"([^\"]*)\""));

    const QStringList manifests =
        QDir(steamappsDir).entryList({ QStringLiteral("appmanifest_*.acf") }, QDir::Files);
    for (const QString& m : manifests) {
        const auto fileMatch = reFile.match(m);
        if (!fileMatch.hasMatch())
            continue;
        QFile f(steamappsDir + QLatin1Char('/') + m);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString acf = QString::fromUtf8(f.readAll());
        const auto mi = reInstall.match(acf);
        if (!mi.hasMatch())
            continue;
        const auto mn = reName.match(acf);
        if (!visit(fileMatch.captured(1), mi.captured(1),
                   mn.hasMatch() ? mn.captured(1).trimmed() : QString()))
            return;
    }
}

// An index that does not know an executable is rebuilt at most this often.
constexpr qint64 kRebuildAfterMs = 30000;

struct LibraryIndex
{
    QHash<QString, SteamApp> apps;   // case-folded installdir -> app
    bool ready = false;
    bool building = false;
    QElapsedTimer builtAt;
};

struct IndexCache
{
    std::mutex mutex;
    std::condition_variable built;
    QHash<QString, LibraryIndex> libraries;   // case-folded steamapps dir
};

// Heap-allocated and never freed: a pool task may still be scanning while
// static destructors run at exit.
IndexCache& indexCache()
{
    static IndexCache* cache = new IndexCache;
    return *cache;
}

// Caller holds the cache mutex.
void startBuild(IndexCache& cache, const QString& key, const QString& steamappsDir)
{
    LibraryIndex& library = cache.libraries[key];
    if (library.building)
        return;
    library.building = true;
    QThreadPool::globalInstance()->start([key, steamappsDir] {
        QHash<QString, SteamApp> apps;
        forEachManifest(steamappsDir, [&apps](const QString& appId, const QString& installDir,
                                              const QString& name) {
            const QString installKey = installDir.toCaseFolded();
            if (!apps.contains(installKey))   // first manifest wins, as in forExecutable
                apps.insert(installKey, SteamApp{ appId, name });
            return true;
        });
        IndexCache& cache = indexCache();
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            LibraryIndex& library = cache.libraries[key];
            library.apps = std::move(apps);
            library.ready = true;
            library.building = false;
            library.builtAt.start();
        }
        cache.built.notify_all();
    });
}
} // namespace

SteamApp SteamAppLookup::forExecutable(const QString& executablePath)
{
    const SteamPath path = steamPathOf(executablePath);
    if (!path.isValid())
        return {};
    SteamApp found;
    forEachManifest(path.steamappsDir, [&](const QString& appId, const QString& installDir,
                                           const QString& name) {
        if (installDir.compare(path.installDir, Qt::CaseInsensitive) != 0)
            return true;
        found = SteamApp{ appId, name };
        return false;
    });
    return found;
}

SteamAppLookup::CachedLookup SteamAppLookup::cachedForExecutable(const QString& executablePath,
                                                                 int waitMs)
{
    const SteamPath path = steamPathOf(executablePath);
    if (!path.isValid())
        return {};
    const QString key = path.steamappsDir.toCaseFolded();
    const QString installKey = path.installDir.toCaseFolded();

    IndexCache& cache = indexCache();
    std::unique_lock<std::mutex> lock(cache.mutex);
    // Looked up afresh each time, never through a kept reference: the hash
    // may rehash while the lock is released during the wait.
    auto answer = [&]() -> CachedLookup {
        const auto library = cache.libraries.constFind(key);
        if (library == cache.libraries.cend())
            return {};
        if (library->ready) {
            const auto it = library->apps.constFind(installKey);
            if (it != library->apps.cend())
                return { *it, false };
        }
        return { {}, library->building || !library->ready };
    };

    {
        const auto library = cache.libraries.constFind(key);
        const bool known = library != cache.libraries.cend() && library->ready;
        if (known && library->apps.contains(installKey))
            return answer();
        if (!known || library->builtAt.elapsed() >= kRebuildAfterMs)
            startBuild(cache, key, path.steamappsDir);
    }
    if (waitMs > 0) {
        cache.built.wait_for(lock, std::chrono::milliseconds(waitMs), [&] {
            const auto library = cache.libraries.constFind(key);
            return library == cache.libraries.cend() || !library->building;
        });
    }
    return answer();
}
