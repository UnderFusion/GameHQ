#pragma once
#include <QString>

// Maps a game executable to the Steam app that installed it, using only the
// library's install manifests (`steamapps/appmanifest_<appid>.acf`). It never
// looks at Steam's controller configuration or any other Steam user data.
struct SteamApp
{
    QString appId;   // decimal Steam AppID, empty when the path is not a Steam install
    QString name;    // the manifest's store name, may be empty
    bool isValid() const { return !appId.isEmpty(); }
};

namespace SteamAppLookup
{
    // `executablePath` must sit inside `…/steamapps/common/<installdir>/…`;
    // anything else (Game Pass, Epic, a Steam shortcut to a non-Steam game)
    // returns an invalid SteamApp without touching the disk. Reads the
    // library's manifests on the calling thread, every call.
    SteamApp forExecutable(const QString& executablePath);

    struct CachedLookup
    {
        SteamApp app;
        // The library's index is still being built: ask again later, the
        // answer may change. False means `app` is the answer for now.
        bool pending = false;
    };
    // Same answer as forExecutable(), for the GUI thread (aud3-p4): each
    // library's manifests are read once into an in-memory index on the thread
    // pool, and this waits at most `waitMs` for that. Lookups against a built
    // index never touch the disk; an executable the index does not know
    // triggers a rebuild only when the index is older than 30 s (a game
    // installed since it was built). Thread-safe.
    CachedLookup cachedForExecutable(const QString& executablePath, int waitMs);
}
