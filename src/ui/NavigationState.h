#pragma once
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

class ConfigManager;

// Last-view memory: which page, settings category, gallery filter and per-game
// overlay category the app reopens on. The rules it implements are the ones
// agreed in docs/product-spec.md ("Navigation memory"):
//
//   * a normal launch restores the page, the settings category and the gallery
//     filter; Help is never restored and collapses to the gallery;
//   * raising the window (tray, summon, --open-gallery) never rewrites the
//     saved view — only the page changes, and only when the caller says so;
//   * a saved game id is validated against the games that still exist before it
//     is applied, otherwise the filter falls back to "every game";
//   * the overlay always follows the foreground game and only remembers the
//     category it was left on, per game;
//   * an explicit one-shot jump (the "clip saved" toast, later) passes
//     Persist::No so it can navigate without overwriting the saved view.
//
// The QML feature object for last-view memory. It depends only on
// ConfigManager, so the rules are testable without the database, QML or a window.
class NavigationState final : public QObject
{
    Q_OBJECT

public:
    explicit NavigationState(ConfigManager* config, QObject* parent = nullptr);

    // Whether a change is written to config.json. Persist::No is the plumbing
    // for transient navigation: the caller still moves, the memory does not.
    enum class Persist { No, Yes };

    struct GalleryFilter
    {
        QString category;
        int gameId = -1;
    };

    // Rewrites a legacy numeric ui.settings_category (releases up to 0.7.10
    // stored the sidebar index) as its stable key, in place and exactly once.
    // Safe to call on every start: a value that is already a key is left alone.
    void migrateLegacyKeys();

    // The remember methods write to config immediately and debounce the disk
    // save. C++-only setters update in-memory config without scheduling a save.
    Q_INVOKABLE QString page() const;
    Q_INVOKABLE void rememberPage(const QString& page);
    void setPage(const QString& page, Persist persist = Persist::Yes);

    Q_INVOKABLE QString settingsCategory() const;
    Q_INVOKABLE void rememberSettingsCategory(const QString& category);
    void setSettingsCategory(const QString& category, Persist persist = Persist::Yes);

    // Validated against the games that currently exist. An id that is gone
    // takes the whole filter back to "every game", because a category narrowed
    // to a deleted game would open on an empty gallery with no visible reason.
    GalleryFilter galleryFilter(const QList<int>& knownGameIds) const;
    void rememberGalleryFilter(const QString& category, int gameId);
    void setGalleryFilter(const QString& category, int gameId, Persist persist = Persist::Yes);

    // "all" when this game has no remembered category. gameId < 0 means no
    // game is in the foreground, which has nothing to remember.
    Q_INVOKABLE QString overlayCategory(int gameId) const;
    Q_INVOKABLE void rememberOverlayCategory(int gameId, const QString& category);
    void setOverlayCategory(int gameId, const QString& category, Persist persist = Persist::Yes);
    // The remembered category resolved into a filter, mirroring
    // SidebarCategories.resolveFilter(): only "all" and "favorites" stay
    // narrowed to the foreground game, every other category is library-wide.
    GalleryFilter overlayFilter(int gameId) const;

    // Called on hide and on quit with the live gallery filter. This also makes
    // views that were only restored durable, without redundant disk writes.
    Q_INVOKABLE void persistView(const QString& page, const QString& galleryCategory,
                                 int galleryGameId);

    // Updates in-memory config in view order without scheduling a disk save.
    void flush(const QString& page, const QString& settingsCategory,
               const QString& galleryCategory, int galleryGameId);
    void saveNow();

    // The vocabularies, in the order the UI presents them. Public so the QML
    // sidebars and the tests share one source of truth for the spellings.
    static const QStringList& pageKeys();
    static const QStringList& settingsCategoryKeys();
    static const QStringList& galleryCategoryKeys();
    static QString overlayKeyFor(int gameId);

private:
    void scheduleSave();

    ConfigManager* m_config;
    QTimer m_saveTimer;
};
