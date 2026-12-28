#include "games/GameDetector.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "core/GameIdentity.h"
#include "core/ProcessIdentity.h"
#include "games/SteamAppLookup.h"
#include "integration/ExternalGameContext.h"

#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QTimeZone>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSet>
#include <QThreadPool>

#include <windows.h>
#include <tlhelp32.h>
#include <winver.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace
{
std::atomic<const integration::ExternalGameContext *> g_externalContext{nullptr};

bool isDescendantProcess(quint32 childPid, quint32 ancestorPid)
{
    if (childPid == 0 || ancestorPid == 0 || childPid == ancestorPid)
        return false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    std::unordered_map<DWORD, DWORD> parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            parents.emplace(entry.th32ProcessID, entry.th32ParentProcessID);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    DWORD current = childPid;
    for (int depth = 0; depth < 16; ++depth) {
        const auto it = parents.find(current);
        if (it == parents.end() || it->second == 0 || it->second == current)
            return false;
        if (it->second == ancestorPid)
            return true;
        current = it->second;
    }
    return false;
}
// Shell / system surfaces that are foreground-able but never a "game".
bool isShellProcess(const QString& exeLower)
{
    static const QStringList kShell = {
        QStringLiteral("explorer.exe"),
        QStringLiteral("searchhost.exe"),
        QStringLiteral("searchapp.exe"),
        QStringLiteral("shellexperiencehost.exe"),
        QStringLiteral("startmenuexperiencehost.exe"),
        QStringLiteral("applicationframehost.exe"),
        QStringLiteral("textinputhost.exe"),
        QStringLiteral("dwm.exe"),
        QStringLiteral("lockapp.exe"),
        // Xbox full screen experience home and Game Bar: full-screen shells,
        // never the game (see integration::isXboxShellSurface).
        QStringLiteral("xboxpcapp.exe"),
        QStringLiteral("gamebar.exe"),
        QStringLiteral("playnite.desktopapp.exe"),
        QStringLiteral("playnite.fullscreenapp.exe"),
        QStringLiteral("gamehq.exe"),   // never screenshot ourselves / the overlay
        // The Snipping Tool's screen-clip layer covers the whole monitor, so the
        // fullscreen test below took it for a game and armed the replay buffer on
        // the desktop (observed 2026-07-17).
        QStringLiteral("snippingtool.exe"),
        QStringLiteral("screenclippinghost.exe"),
        QStringLiteral("screensketch.exe"),
    };
    return kShell.contains(exeLower);
}

// Overlay surfaces: fullscreen, but never a game — the class fix behind the
// per-process list above, which only ever catches the names we already know.
//
// A game's own render window cannot carry these. A flip-model D3D swapchain
// cannot present to a WS_EX_LAYERED window (layered windows go through DWM
// redirection), and no game's main window is click-through, a tool palette, or
// refuses activation. Overlays and HUDs are exactly what these mark.
bool isOverlayWindow(HWND hwnd)
{
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    return (ex & WS_EX_LAYERED) || (ex & WS_EX_TRANSPARENT)
        || (ex & WS_EX_TOOLWINDOW) || (ex & WS_EX_NOACTIVATE);
}

// Generic executable base names shared by many games (mostly Unreal Engine
// projects that ship as "Client-Win64-Shipping.exe" etc.). For these the real
// title is the project folder, not the exe, so we fall back to the path.
bool isGenericExeBase(const QString& baseLower)
{
    static const QStringList kGeneric = {
        QStringLiteral("ue4game"),  QStringLiteral("ue5game"),
        QStringLiteral("game"),     QStringLiteral("client"),
        QStringLiteral("server"),   QStringLiteral("launcher"),
        QStringLiteral("shipping"), QStringLiteral("gamelaunchhelper"),
    };
    return kGeneric.contains(baseLower);
}

// Strip Unreal/platform/config decorations: "-Win64-Shipping", "-WinGDK-Test",
// "-Shipping", trailing "-Win64" etc. A separator must precede the token so we
// never chop a real word glued to the title (e.g. a game named "…Final").
// Case-insensitive, applied until nothing more matches so stacked suffixes
// ("-Win64-Shipping") all come off.
QString stripBuildSuffixes(QString name)
{
    static const QRegularExpression re(
        QStringLiteral("[-_. ]+(Win64|Win32|WinGDK|x64|x86|"
                       "Shipping|Development|DebugGame|Debug|Test)$"),
        QRegularExpression::CaseInsensitiveOption);
    QString prev;
    do {
        prev = name;
        name.replace(re, QString());
    } while (name != prev && !name.isEmpty());
    return name;
}

// Insert spaces at camelCase / letter-digit boundaries so run-together titles
// read naturally: "Cyberpunk2077" -> "Cyberpunk 2077", "DOOMEternal" -> "DOOM
// Eternal". Acronyms like "BBQ" are left intact.
QString splitWords(QString name)
{
    static const QRegularExpression lowerUpper(QStringLiteral("([a-z0-9])([A-Z])"));
    static const QRegularExpression acronymWord(QStringLiteral("([A-Z]+)([A-Z][a-z])"));
    static const QRegularExpression letterDigit(QStringLiteral("([A-Za-z])([0-9])"));
    name.replace(acronymWord, QStringLiteral("\\1 \\2"));
    name.replace(lowerUpper, QStringLiteral("\\1 \\2"));
    name.replace(letterDigit, QStringLiteral("\\1 \\2"));
    return name;
}

// Full image path -> human-readable game title. `fullPath` may be empty (only
// the exe name known), in which case the generic-name folder fallback is skipped.
QString prettifyGameName(const QString& exe, const QString& fullPath = QString())
{
    QString base = exe;
    if (base.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
        base.chop(4);
    base = stripBuildSuffixes(base);

    // Generic UE exe ("Client-Win64-Shipping") -> use the project folder, which
    // is the directory just above "Binaries" (…/<Game>/Binaries/Win64/x.exe).
    if (!fullPath.isEmpty() && isGenericExeBase(base.toLower())) {
        const QStringList segs =
            QDir::fromNativeSeparators(fullPath).split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (int i = segs.size() - 1; i > 0; --i) {
            if (segs.at(i).compare(QStringLiteral("Binaries"), Qt::CaseInsensitive) == 0) {
                base = segs.at(i - 1);
                break;
            }
        }
        // No Binaries folder? fall back to the exe's own parent directory.
        if (isGenericExeBase(base.toLower()) && segs.size() >= 2)
            base = segs.at(segs.size() - 2);
    }

    // Separators -> spaces, then split run-together words, then tidy whitespace.
    base.replace(QRegularExpression(QStringLiteral("[-_.]+")), QStringLiteral(" "));
    base = splitWords(base);
    base = base.simplified();

    return base.isEmpty() ? QStringLiteral("Unknown Game") : base;
}

// Raw window caption. Games usually set this to their marketing title, so it is
// often the ONLY place the real name appears when the exe is an engine codename
// (e.g. "BBQ-Win64-Shipping.exe" for "The First Berserker: Khazan").
QString readWindowTitle(HWND hwnd)
{
    wchar_t buf[512] = {};
    const int n = GetWindowTextW(hwnd, buf, 512);
    return (n > 0) ? QString::fromWCharArray(buf, n).simplified() : QString();
}

// Read one StringFileInfo field ("ProductName", "FileDescription") from the
// exe's version resource, using whatever language/codepage the file ships.
QString readVersionString(const QString& fullPath, const wchar_t* field)
{
    if (fullPath.isEmpty())
        return {};
    const std::wstring path = fullPath.toStdWString();

    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0)
        return {};

    QByteArray blob(static_cast<int>(size), Qt::Uninitialized);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, blob.data()))
        return {};

    struct LangCp { WORD lang; WORD cp; };
    LangCp* xlate = nullptr;
    UINT xlateBytes = 0;
    if (!VerQueryValueW(blob.constData(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&xlate), &xlateBytes)
        || xlateBytes < sizeof(LangCp)) {
        return {};
    }

    const UINT count = xlateBytes / sizeof(LangCp);
    for (UINT i = 0; i < count; ++i) {
        wchar_t sub[128];
        swprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\%ls",
                 xlate[i].lang, xlate[i].cp, field);
        wchar_t* val = nullptr;
        UINT valLen = 0;
        if (VerQueryValueW(blob.constData(), sub, reinterpret_cast<void**>(&val), &valLen)
            && valLen > 1) {
            return QString::fromWCharArray(val, valLen - 1).simplified();
        }
    }
    return {};
}

// Steam stores the real store name in each library's `appmanifest_<appid>.acf`
// — the true marketing title even when the exe is an engine codename
// ("BBQ"/"KZ" → the real title). SteamAppLookup owns the manifest scan.
//
// This runs on the GUI thread (FramePumpService / CurrentGameService ticks).
// The scan used to run here in full, for every new executable and again for
// any that fell out of the 4-entry cache below (aud3-p4). Now each library is
// indexed once on the thread pool and this waits at most kTitleWaitMs for it:
// long enough for a warm library, so the first title is normally already the
// Steam one, but a cold or slow disk can no longer freeze the interface. Then
// `pending` is set and a later tick picks the name up.
constexpr int kTitleWaitMs = 100;

QString steamTitleForPath(const QString& fullPath, bool* pending, int waitMs = kTitleWaitMs)
{
    const SteamAppLookup::CachedLookup lookup =
        SteamAppLookup::cachedForExecutable(fullPath, waitMs);
    *pending = lookup.pending;
    return lookup.app.name;
}

// Is `cand` a usable human-facing title (vs. junk, a build artifact, or the bare
// exe/codename)? Used to decide whether a richer source beats the exe fallback.
bool isPlausibleTitle(const QString& cand, const QString& exeBase)
{
    if (cand.isEmpty() || cand.size() < 2 || cand.size() > 80)
        return false;
    if (!cand.contains(QRegularExpression(QStringLiteral("[A-Za-z]"))))
        return false;                                   // needs at least one letter
    // Reject leftover build decorations ("…-Win64-Shipping", "UE4Game", etc.).
    static const QRegularExpression junk(
        QStringLiteral("Win64|Win32|WinGDK|Shipping|Development|DebugGame"),
        QRegularExpression::CaseInsensitiveOption);
    if (cand.contains(junk))
        return false;
    // Reject the literal exe name / codename — that is what we are trying to beat.
    if (cand.compare(exeBase, Qt::CaseInsensitive) == 0)
        return false;
    return true;
}

// The two version resource fields of an executable, read on a worker thread: a
// game can sit on a sleeping or busy disk, and the reader is the GUI thread.
struct VersionTitles
{
    std::mutex mutex;
    std::condition_variable finished;
    bool ready = false;
    QString productName;
    QString fileDesc;
};

std::shared_ptr<VersionTitles> startVersionRead(const QString& fullPath)
{
    auto titles = std::make_shared<VersionTitles>();
    if (fullPath.isEmpty()) {
        titles->ready = true;
        return titles;
    }
    // Heap-allocated and never freed, like the Steam index: a read may still be
    // running while static destructors run at exit.
    static QThreadPool& pool = *[] {
        auto* created = new QThreadPool;
        created->setObjectName(QStringLiteral("GameHQ title reader"));
        created->setMaxThreadCount(2);
        return created;
    }();
    pool.start([titles, fullPath] {
        QString product = readVersionString(fullPath, L"ProductName");
        QString description = readVersionString(fullPath, L"FileDescription");
        {
            std::lock_guard<std::mutex> lock(titles->mutex);
            titles->productName = std::move(product);
            titles->fileDesc = std::move(description);
            titles->ready = true;
        }
        titles->finished.notify_all();
    });
    return titles;
}

// The title sources that cost disk I/O: a Steam library scan plus two version
// resource reads. All three describe the executable file, so they cannot change
// while a process lives — unlike the window caption, which games rewrite freely.
struct TitleSources
{
    QString fromExe;
    QString steamName;
    bool    steamPending = false;   // Steam index still building: ask again
    QString productName;
    QString fileDesc;
    std::shared_ptr<VersionTitles> version;   // set until its answer was taken

    // Waits at most `waitMs` for the version fields; later ticks ask again.
    void takeVersion(int waitMs)
    {
        if (!version)
            return;
        std::unique_lock<std::mutex> lock(version->mutex);
        if (!version->finished.wait_for(lock, std::chrono::milliseconds(waitMs),
                                        [this] { return version->ready; }))
            return;
        productName = version->productName;
        fileDesc = version->fileDesc;
        lock.unlock();
        version.reset();
    }
};

// Memoized so the 1.5 s autoTick does not re-read the disk on the GUI thread
// every tick. Keyed by the executable's full path: these sources describe the
// file, so alternating focus between two apps (or a relaunch changing the pid)
// must not trigger another Steam manifest scan. A small LRU keeps the last few
// executables warm; anything older is simply re-read on demand.
constexpr int kTitleSourceCacheSize = 16;

struct TitleSourceEntry
{
    QString      key;                 // case-folded full path (bare exe if none)
    TitleSources sources;
    quint64      lastUsed = 0;        // LRU stamp
};

TitleSources titleSourcesFor(unsigned long pid, const QString& exe,
                             const QString& fullPath, const QString& winTitle)
{
    static QMutex mutex;
    static TitleSourceEntry entries[kTitleSourceCacheSize];
    static quint64 useCounter = 0;

    const QString key = (fullPath.isEmpty() ? exe : fullPath).toCaseFolded();

    QMutexLocker lock(&mutex);
    const quint64 stamp = ++useCounter;
    TitleSourceEntry* slot = nullptr;
    TitleSourceEntry* oldest = &entries[0];
    for (TitleSourceEntry& entry : entries) {
        if (!entry.key.isEmpty() && entry.key == key) {
            entry.lastUsed = stamp;
            entry.sources.takeVersion(0);
            if (entry.sources.steamPending) {
                // The library index was not ready on the first lookup; poll it
                // without waiting until it answers.
                entry.sources.steamName =
                    steamTitleForPath(fullPath, &entry.sources.steamPending, 0);
                if (!entry.sources.steamPending)
                    qInfo().noquote() << "GameDetector Steam title for" << exe << "resolved late:"
                                      << (entry.sources.steamName.isEmpty()
                                              ? QStringLiteral("<none>") : entry.sources.steamName);
            }
            return entry.sources;        // hit: no disk I/O and no log line
        }
        if (!slot && entry.key.isEmpty())
            slot = &entry;               // first free slot
        if (entry.lastUsed < oldest->lastUsed)
            oldest = &entry;
    }
    if (!slot)
        slot = oldest;                   // full: evict the least recently used

    TitleSources& cached = slot->sources;
    cached.fromExe     = prettifyGameName(exe, fullPath);
    cached.productName.clear();
    cached.fileDesc.clear();
    cached.version     = startVersionRead(fullPath);
    cached.steamName   = steamTitleForPath(fullPath, &cached.steamPending);
    cached.takeVersion(kTitleWaitMs);
    slot->key      = key;
    slot->lastUsed = stamp;

    qInfo().noquote() << "GameDetector title candidates for" << exe
                      << "| pid:" << pid
                      << "| steam:" << (cached.steamPending ? QStringLiteral("<pending>")
                                        : cached.steamName.isEmpty() ? QStringLiteral("<none>") : cached.steamName)
                      << "| window:" << (winTitle.isEmpty() ? QStringLiteral("<none>") : winTitle)
                      << "| ProductName:" << (cached.version ? QStringLiteral("<pending>")
                                              : cached.productName.isEmpty() ? QStringLiteral("<none>") : cached.productName)
                      << "| FileDescription:" << (cached.version ? QStringLiteral("<pending>")
                                                  : cached.fileDesc.isEmpty() ? QStringLiteral("<none>") : cached.fileDesc)
                      << "| fromExe:" << cached.fromExe
                      << "| path:" << (fullPath.isEmpty() ? QStringLiteral("<none>") : fullPath);
    return cached;
}

// Pick the best display title across all available sources, preferring
// human-facing metadata (window caption → ProductName → FileDescription) over
// the exe/codename fallback.
QString resolveTitle(unsigned long pid, const QString& exe,
                     const QString& fullPath, const QString& winTitle)
{
    QString exeBase = exe;
    if (exeBase.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
        exeBase.chop(4);

    const TitleSources src = titleSourcesFor(pid, exe, fullPath, winTitle);

    // Steam's manifest name is the authoritative store title — trust it first.
    if (isPlausibleTitle(src.steamName, exeBase))
        return src.steamName;

    // winTitle stays live: a game that sets its caption late must still win.
    const QString candidates[] = { winTitle, src.productName, src.fileDesc };
    for (const QString& c : candidates) {
        if (isPlausibleTitle(c, exeBase))
            return c;
    }
    return src.fromExe;
}
} // namespace

namespace
{
void describeWindow(HWND hwnd, ForegroundGame& g)
{
    g.hwnd = hwnd;
    g.valid = true;

    QString fullPath;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    g.pid = pid;
    if (pid) {
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (proc) {
            ProcessIdentity::creationTimeOf(proc, g.processStarted);
            const QString imagePath = ProcessIdentity::imagePathOf(proc);
            if (!imagePath.isEmpty()) {
                fullPath = imagePath;
                g.executablePath = fullPath;
                g.processName = QFileInfo(fullPath).fileName();
            }
            CloseHandle(proc);
        }
    }
    g.windowTitle = readWindowTitle(hwnd);
    g.gameName = resolveTitle(g.pid, g.processName, fullPath, g.windowTitle);

    RECT wr = {};
    GetWindowRect(hwnd, &wr);
    g.x = wr.left;
    g.y = wr.top;
    g.w = wr.right - wr.left;
    g.h = wr.bottom - wr.top;

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        const RECT& m = mi.rcMonitor;
        g.isFullscreen = wr.left <= m.left && wr.top <= m.top
                         && wr.right >= m.right && wr.bottom >= m.bottom;
    }

    g.isExcludedProcess = isShellProcess(g.processName.toLower());
    // Console Overlay is hosted by Playnite. Its menu is an untitled,
    // full-monitor, topmost WPF window. An ordinary library window doesn't
    // extend a background recording session.
    const QString host = g.processName.toLower();
    g.isPlaynitePauseMenu = (host == QStringLiteral("playnite.fullscreenapp.exe")
                             || host == QStringLiteral("playnite.desktopapp.exe"))
        && g.isFullscreen && g.windowTitle.isEmpty()
        && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST);
    // "Covers the monitor" alone is not a game: it also matches every overlay,
    // which is how the replay buffer ended up recording the desktop.
    g.isOverlaySurface = isOverlayWindow(hwnd);
    g.isGame = g.isFullscreen && !g.isExcludedProcess && !g.isOverlaySurface;
}

// The launched process plus every descendant, from one process snapshot.
QSet<DWORD> processTree(DWORD rootPid)
{
    QSet<DWORD> tree{rootPid};
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return tree;
    std::unordered_map<DWORD, DWORD> parents;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            parents.emplace(entry.th32ProcessID, entry.th32ParentProcessID);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    // Launchers are shallow; a few passes reach every grandchild.
    for (int depth = 0; depth < 16; ++depth) {
        const qsizetype before = tree.size();
        for (const auto& [pid, parent] : parents) {
            if (pid != parent && tree.contains(parent))
                tree.insert(pid);
        }
        if (tree.size() == before)
            break;
    }
    return tree;
}

bool isCloaked(HWND hwnd)
{
    // Resolved at runtime so every target linking this file needs no dwmapi.
    using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
    static const auto getAttribute = [] {
        HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dwm ? reinterpret_cast<DwmGetWindowAttributeFn>(
                         GetProcAddress(dwm, "DwmGetWindowAttribute"))
                   : nullptr;
    }();
    constexpr DWORD kDwmwaCloaked = 14; // DWMWA_CLOAKED
    DWORD cloaked = 0;
    return getAttribute
        && SUCCEEDED(getAttribute(hwnd, kDwmwaCloaked, &cloaked, sizeof(cloaked)))
        && cloaked != 0;
}

struct WindowSearch
{
    QSet<DWORD> pids;
    HWND best = nullptr;
    long long bestArea = 0;
};

BOOL CALLBACK collectGameWindow(HWND hwnd, LPARAM param)
{
    auto* search = reinterpret_cast<WindowSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!search->pids.contains(pid) || !IsWindowVisible(hwnd) || IsIconic(hwnd)
        || GetWindow(hwnd, GW_OWNER) || isOverlayWindow(hwnd) || isCloaked(hwnd)) {
        return TRUE;
    }
    RECT r = {};
    GetWindowRect(hwnd, &r);
    const long long area = static_cast<long long>(r.right - r.left) * (r.bottom - r.top);
    if (area > search->bestArea) {
        search->best = hwnd;
        search->bestArea = area;
    }
    return TRUE;
}

QDateTime processStartedUtc(quint64 fileTime);
integration::ReportedProcess lookupReportedProcess(quint32 pid);

// Xbox mode can keep its own shell window in front of a game Playnite
// launched. Hand capture to that game only when Windows confirms the window
// belongs to the launched process tree and covers its monitor; anything
// weaker keeps the normal "not a game" answer.
bool playniteGameBehindShell(const integration::ExternalGameContext& context,
                             ForegroundGame& out)
{
    for (const integration::ExternalGameSession& session : context.launchedSessions()) {
        WindowSearch search;
        search.pids = processTree(static_cast<DWORD>(session.startedProcessId));
        EnumWindows(collectGameWindow, reinterpret_cast<LPARAM>(&search));
        if (!search.best)
            continue;
        ForegroundGame candidate;
        candidate.valid = true;
        describeWindow(search.best, candidate);
        if (!candidate.isGame || !integration::matchesLaunchedProcess(
                session, candidate.pid,
                [&](quint32 child, quint32) { return search.pids.contains(child); },
                processStartedUtc(candidate.processStarted), lookupReportedProcess))
            continue;
        candidate.viaShellFallback = true;
        candidate.hasExternalIdentity = true;
        candidate.externalSource = session.sourceId;
        candidate.externalSessionId = session.sessionId;
        candidate.externalId = session.playniteGameId;
        if (!session.name.isEmpty())
            candidate.gameName = session.name;
        out = candidate;
        return true;
    }
    return false;
}

// Process creation FILETIME (100 ns ticks since 1601) as a UTC time; invalid
// when the creation time could not be read.
QDateTime processStartedUtc(quint64 fileTime)
{
    constexpr qint64 kEpochDeltaMs = 11644473600000LL; // 1601-01-01 to 1970-01-01
    if (fileTime == 0)
        return {};
    return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(fileTime / 10000) - kEpochDeltaMs,
                                          QTimeZone::UTC);
}

// Whether the process Playnite reported for a launch still runs, and from
// where (#43). A process GameHQ may not open still runs; its path stays
// unknown, which never vouches for an install folder.
integration::ReportedProcess lookupReportedProcess(quint32 pid)
{
    integration::ReportedProcess facts;
    if (pid == 0)
        return facts;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        facts.running = GetLastError() == ERROR_ACCESS_DENIED;
        return facts;
    }
    DWORD exitCode = 0;
    if (GetExitCodeProcess(process, &exitCode) && exitCode != STILL_ACTIVE) {
        CloseHandle(process);
        return facts;
    }
    facts.running = true;
    facts.executablePath = ProcessIdentity::imagePathOf(process);
    quint64 created = 0;
    if (ProcessIdentity::creationTimeOf(process, created))
        facts.startedUtc = processStartedUtc(created);
    CloseHandle(process);
    return facts;
}

// Opens every process on the PC, so never on the GUI thread.
QList<integration::RunningProcess> readRunningProcesses()
{
    QList<integration::RunningProcess> processes;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (Process32FirstW(snapshot, &entry)) {
            do {
                integration::RunningProcess process;
                process.pid = entry.th32ProcessID;
                process.parentPid = entry.th32ParentProcessID;
                if (const HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                                      entry.th32ProcessID)) {
                    process.executablePath = ProcessIdentity::imagePathOf(handle);
                    CloseHandle(handle);
                }
                processes.append(process);
            } while (Process32NextW(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }
    return processes;
}

struct ProcessListCache
{
    ProcessListCache() { pool.setObjectName(QStringLiteral("GameHQ process list")); }
    std::mutex mutex;
    std::condition_variable updated;
    QList<integration::RunningProcess> processes;
    QElapsedTimer age;
    bool updating = false;
    QThreadPool pool;
};

// Every running process with its parent and, where readable, its executable,
// for the folder-only launch match (#43 hardening). current() asks on every
// capture tick, so one listing serves all callers for a second and is then
// renewed on a worker thread while the callers keep using it. Only a listing
// too old to trust is waited for, and briefly; without one there is no match,
// and the next tick asks again.
QList<integration::RunningProcess> listRunningProcesses()
{
    constexpr qint64 kRenewAfterMs = 1000;
    constexpr qint64 kTooOldMs = 5000;
    constexpr auto kWait = std::chrono::milliseconds(100);
    // Heap-allocated and never freed, like the Steam index: a listing may still
    // be running while static destructors run at exit.
    static ProcessListCache& cache = *new ProcessListCache;

    std::unique_lock<std::mutex> lock(cache.mutex);
    const auto olderThan = [](qint64 ms) {
        return !cache.age.isValid() || cache.age.elapsed() >= ms;
    };
    if (olderThan(kRenewAfterMs) && !cache.updating) {
        cache.updating = true;
        cache.pool.start([] {
            QList<integration::RunningProcess> processes = readRunningProcesses();
            {
                std::lock_guard<std::mutex> guard(cache.mutex);
                cache.processes = std::move(processes);
                cache.age.start();
                cache.updating = false;
            }
            cache.updated.notify_all();
        });
    }
    if (olderThan(kTooOldMs)) {
        cache.updated.wait_for(lock, kWait, [] { return !cache.updating; });
        if (olderThan(kTooOldMs))
            return {};
    }
    return cache.processes;
}

// current() runs on every capture tick; log only when the outcome changes.
std::atomic<quintptr> g_lastShellOutcome{0};

void logShellOutcome(const ForegroundGame& shell, const ForegroundGame* game)
{
    const quintptr key = game ? reinterpret_cast<quintptr>(game->hwnd) : 1;
    if (g_lastShellOutcome.exchange(key) == key)
        return;
    if (game) {
        qInfo().noquote() << "GameDetector: Xbox shell foreground" << shell.processName
                          << "- using verified Playnite game" << game->processName
                          << "(pid" << game->pid << ")";
    } else {
        qInfo().noquote() << "GameDetector: Xbox shell foreground" << shell.processName
                          << "and no verified fullscreen Playnite game window;"
                          << "capture stays gated";
    }
}
// current() runs on every capture tick: describe the Playnite match only when
// the foreground process, its match or the Playnite sessions change, and only
// while a Playnite game is running (#43). The window title is left out: it
// can hold private text.
std::atomic<size_t> g_lastPlayniteMatch{0};
// Session updates can change the key often: at most 12 explanations a minute,
// each costing a process snapshot. A denied explanation is retried, so the
// state current when the window reopens is still logged.
QMutex g_playniteMatchLogLock;
integration::DiagnosticLogBudget g_playniteMatchLogBudget{12, 60 * 1000};

bool allowPlayniteMatchLog()
{
    bool reportSuppressed = false;
    bool allowed = false;
    {
        QMutexLocker locker(&g_playniteMatchLogLock);
        allowed = g_playniteMatchLogBudget.allow(static_cast<qint64>(GetTickCount64()),
                                                 reportSuppressed);
    }
    if (reportSuppressed)
        qInfo().noquote() << "GameDetector: some Playnite match explanations were suppressed";
    return allowed;
}

void logPlayniteMatch(const integration::ExternalGameContext& context, const ForegroundGame& g,
                      integration::MatchConfidence confidence)
{
    if (context.sessionCount() == 0) {
        g_lastPlayniteMatch.store(0);
        return;
    }
    // A session update (pid reported, game stopped, snapshot) re-explains the
    // match even when the same process keeps the foreground.
    const size_t key = qHashMulti(0x43, g.pid, g.processStarted, static_cast<int>(confidence),
                                  context.stateVersion()) | 1;
    if (g_lastPlayniteMatch.exchange(key) == key)
        return;
    if (!allowPlayniteMatchLog()) {
        g_lastPlayniteMatch.store(0);
        return;
    }
    const QDateTime started = processStartedUtc(g.processStarted);
    qInfo().noquote() << QStringLiteral(
        "GameDetector: Playnite match for %1 pid %2 (started %3, %4): %5, windowed capture %6; %7")
        .arg(g.processName, QString::number(g.pid),
             started.isValid() ? started.toString(QStringLiteral("HH:mm:ss.zzz'Z'"))
                               : QStringLiteral("unknown"),
             g.isFullscreen ? QStringLiteral("fullscreen") : QStringLiteral("windowed"),
             integration::matchConfidenceName(confidence),
             integration::ExternalGameMatch{confidence, {}}.authorizesWindowedCapture()
                 ? QStringLiteral("allowed") : QStringLiteral("not allowed"),
             context.explainForeground(static_cast<quint32>(g.pid), g.executablePath,
                                       [](quint32 child, quint32 ancestor) {
                                           return isDescendantProcess(child, ancestor);
                                       }, started, lookupReportedProcess));
}
} // namespace

QString GameDetector::describeEligibility(const ForegroundGame& g, const ConfigManager* config)
{
    if (!g.valid)
        return QStringLiteral("no foreground window");
    const QString mode = config ? config->value(ConfigKeys::CaptureMode).toString()
                                : QStringLiteral("only_in_games");
    const auto yesNo = [](bool value) { return value ? QStringLiteral("yes") : QStringLiteral("no"); };
    return QStringLiteral("foreground %1 pid %2, %3x%4 %5, game %6, excluded %7, overlay %8, "
                          "Playnite match %9, capture mode %10")
        .arg(g.processName.isEmpty() ? QStringLiteral("unknown") : g.processName,
             QString::number(g.pid), QString::number(g.w), QString::number(g.h),
             g.isFullscreen ? QStringLiteral("fullscreen") : QStringLiteral("windowed"),
             yesNo(g.isGame), yesNo(g.isExcludedProcess), yesNo(g.isOverlaySurface),
             integration::matchConfidenceName(static_cast<integration::MatchConfidence>(g.externalMatch)),
             mode);
}

ForegroundGame GameDetector::current()
{
    ForegroundGame g;

    HWND hwnd = GetForegroundWindow();
    if (!hwnd)
        return g;
    g.valid = true;
    describeWindow(hwnd, g);

    const integration::ExternalGameContext *context = g_externalContext.load();
    if (context && !g.isGame
        && integration::isXboxShellSurface(g.processName, g.windowTitle)) {
        ForegroundGame game;
        if (playniteGameBehindShell(*context, game)) {
            logShellOutcome(g, &game);
            return game;
        }
        logShellOutcome(g, nullptr);
    } else if (context) {
        g_lastShellOutcome.store(0);
    }
    if (context && !g.isExcludedProcess && !g.isOverlaySurface) {
        const integration::ExternalGameMatch match = GameDetector::matchExternal(g, g.isGame);
        GameDetector::applyExternalMatch(g, match);
        logPlayniteMatch(*context, g, match.confidence);
    } else if (context) {
        g_lastPlayniteMatch.store(0);
    }
    return g;
}

integration::ExternalGameMatch GameDetector::matchExternal(const ForegroundGame& g, bool alreadyGame)
{
    const integration::ExternalGameContext* context = g_externalContext.load();
    if (!context)
        return {};
    return context->matchForeground(static_cast<quint32>(g.pid), g.executablePath, alreadyGame,
                                    isDescendantProcess, processStartedUtc(g.processStarted),
                                    lookupReportedProcess, listRunningProcesses);
}

void GameDetector::applyExternalMatch(ForegroundGame& g, const integration::ExternalGameMatch& match)
{
    if (match.confidence != integration::MatchConfidence::None) {
        g.hasExternalIdentity = true;
        g.externalSource = match.session.sourceId;
        g.externalSessionId = match.session.sessionId;
        g.externalId = match.session.playniteGameId;
        if (!match.session.name.isEmpty())
            g.gameName = match.session.name;
        // An exact process, its descendant, the selected play action's
        // executable or the launcher-started program of a store launch
        // identifies a windowed game. A directory hint alone cannot.
        if (match.authorizesWindowedCapture() && !g.isGame) {
            g.isGame = true;
            g.externallyAuthorized = true;
        }
    }
    g.externalMatch = static_cast<int>(match.confidence);
}

void GameDetector::setExternalContext(const integration::ExternalGameContext *context)
{
    g_externalContext.store(context);
}

bool GameDetector::sameCaptureTarget(const ForegroundGame& first, const ForegroundGame& second)
{
    return first.valid && second.valid && first.hwnd && first.hwnd == second.hwnd
        && first.pid && first.pid == second.pid
        && first.processStarted == second.processStarted
        && first.hasExternalIdentity == second.hasExternalIdentity
        && first.externalSource == second.externalSource
        && first.externalSessionId == second.externalSessionId
        && first.externalId == second.externalId;
}

bool GameDetector::windowBelongsToProcess(void* hwnd, unsigned long pid)
{
    DWORD ownerPid = 0;
    return hwnd && pid && GetWindowThreadProcessId(static_cast<HWND>(hwnd), &ownerPid)
        && ownerPid == pid;
}

bool GameDetector::windowMatchesProcess(void* hwnd, unsigned long pid, quint64 started)
{
    if (!windowBelongsToProcess(hwnd, pid))
        return false;
    if (!started)
        return true;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    quint64 creationTime = 0;
    const bool matches = ProcessIdentity::creationTimeOf(process, creationTime) && creationTime == started;
    CloseHandle(process);
    return matches;
}

bool GameDetector::captureWindowAvailable(void* window)
{
    const auto hwnd = static_cast<HWND>(window);
    return hwnd && IsWindowVisible(hwnd) && !IsIconic(hwnd) && !isCloaked(hwnd);
}

bool GameDetector::onInputDesktop()
{
    const HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input)
        return false;
    wchar_t inputName[128]{}, threadName[128]{};
    const bool matches = GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), nullptr)
        && GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME,
                                     threadName, sizeof(threadName), nullptr)
        && lstrcmpiW(inputName, threadName) == 0;
    CloseDesktop(input);
    return matches;
}

bool GameDetector::canRetainCaptureTarget(const ForegroundGame& target, const ConfigManager* config)
{
    const bool explicitlyAllowed = config
        && config->value(ConfigKeys::CaptureMode).toString() == QLatin1String("whitelist");
    if (target.isExcludedProcess || target.isOverlaySurface || target.isPlaynitePauseMenu
        || (!target.isGame && !explicitlyAllowed)
        || !shouldCapture(target, config)
        || !windowMatchesProcess(target.hwnd, target.pid, target.processStarted))
        return false;
    if (target.hasExternalIdentity) {
        const auto* context = g_externalContext.load();
        if (!context) return false;
        // In Only in games the match's authorization is the permission itself:
        // it must be granted again, or capture (pinned, background or in front)
        // stops, and only the heuristic's own verdict may lend weight to a
        // folder hint. Always and the whitelist permit by mode or by path.
        const bool gameOnly = !explicitlyAllowed
            && (!config || config->value(ConfigKeys::CaptureMode).toString() != QLatin1String("always"));
        const bool reprove = gameOnly && target.externallyAuthorized;
        const bool heuristicGame = target.isGame && !reprove;
        const auto match = matchExternal(target, heuristicGame);
        return integration::retainsExternalIdentity(match, reprove,
                                                    target.externalSource, target.externalSessionId,
                                                    target.externalId);
    }
    return true;
}

bool GameDetector::canRetainBehindPauseMenu(const ForegroundGame& menu,
                                           const ForegroundGame& target,
                                           const ConfigManager* config)
{
    return menu.isPlaynitePauseMenu && canRetainCaptureTarget(target, config);
}

bool GameDetector::isConfirmedGame(const ForegroundGame& g)
{
    return g.valid && g.hasExternalIdentity;
}

bool GameDetector::shouldCapture(const ForegroundGame& g, const ConfigManager* config)
{
    if (!g.valid || g.w <= 0 || g.h <= 0)
        return false;
    const QString captureMode = config ? config->value(ConfigKeys::CaptureMode).toString()
                                       : QStringLiteral("only_in_games");
    if (captureMode == QStringLiteral("always"))
        return true;
    if (g.isExcludedProcess || g.isOverlaySurface)
        return false;
    if (captureMode == QStringLiteral("whitelist")) {
        const QStringList paths = config->value(ConfigKeys::CaptureAllowedExecutables).toStringList();
        if (paths.isEmpty() || !QDir::isAbsolutePath(g.executablePath))
            return false;
        return paths.contains(GameIdentity::executableKey(g.executablePath), Qt::CaseInsensitive);
    }
    return g.isGame;
}
