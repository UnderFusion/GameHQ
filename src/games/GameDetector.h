#pragma once
#include <QString>

namespace integration { class ExternalGameContext; struct ExternalGameMatch; }
class ConfigManager;

// Identifies the current foreground window and decides whether it is a
// capturable "game" under the active capture.mode (docs/capture-engine.md).
// Fullscreen heuristic: the window rect covers its whole monitor. Windows
// shell surfaces (Explorer, Start, GameHQ itself…) are never treated as games.

struct ForegroundGame
{
    bool valid = false;          // a foreground window was found
    bool isGame = false;         // passes the "in a game" heuristic
    bool isFullscreen = false;   // window rect == monitor rect
    bool isExcludedProcess = false; // shell/system/GameHQ surfaces are never games
    bool isOverlaySurface = false;
    bool isPlaynitePauseMenu = false;
    bool hasExternalIdentity = false;
    // isGame holds only because the Playnite match authorized windowed capture;
    // the heuristic alone did not. Retention must re-prove that authorization.
    bool externallyAuthorized = false;
    bool viaShellFallback = false; // Xbox shell in front; target is the verified Playnite game
    QString externalSource;
    QString externalId;
    QString externalSessionId;
    int externalMatch = 0;       // integration::MatchConfidence, for diagnostics
    QString processName;         // e.g. "Cyberpunk2077.exe"
    QString executablePath;      // full foreground executable path, when Windows exposes it
    QString gameName;            // resolved display title (best of the sources below)
    QString windowTitle;         // raw window caption (GetWindowTextW)
    unsigned long pid = 0;       // foreground process id (for process-scoped audio)
    quint64 processStarted = 0;  // process creation FILETIME
    void* hwnd = nullptr;        // HWND (opaque here; cast in the .cpp)
    int x = 0, y = 0, w = 0, h = 0;   // window rect in screen space
};

namespace GameDetector
{
    ForegroundGame current();
    void setExternalContext(const integration::ExternalGameContext *context);
    // The Playnite match for a window, with Windows' process facts (none
    // without a context). alreadyGame: GameHQ's own heuristic calls it a game.
    integration::ExternalGameMatch matchExternal(const ForegroundGame& g, bool alreadyGame);
    // Records a Playnite match on the window GameHQ found, as current() does:
    // identity, name, and windowed authorization where the match grants it.
    void applyExternalMatch(ForegroundGame& g, const integration::ExternalGameMatch& match);

    bool shouldCapture(const ForegroundGame& g, const ConfigManager* config);
    // Whether something other than the window's looks says it is a game. isGame
    // alone does not: a browser or a video player in full screen passes it too,
    // with a new title, and so a new name, for every page or file.
    bool isConfirmedGame(const ForegroundGame& g);
    // One log-safe line on why a window is or isn't capturable (no window title).
    QString describeEligibility(const ForegroundGame& g, const ConfigManager* config);
    bool sameCaptureTarget(const ForegroundGame& first, const ForegroundGame& second);
    bool windowBelongsToProcess(void* hwnd, unsigned long pid);
    bool windowMatchesProcess(void* hwnd, unsigned long pid, quint64 processStarted);
    bool canRetainCaptureTarget(const ForegroundGame& target, const ConfigManager* config);
    bool captureWindowAvailable(void* hwnd);
    bool onInputDesktop();
    bool canRetainBehindPauseMenu(const ForegroundGame& menu, const ForegroundGame& target,
                                  const ConfigManager* config);
}
