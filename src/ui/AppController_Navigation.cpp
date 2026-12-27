// AppController: gallery navigation and context.
#include "ui/AppController.h"
#include "storage/CaptureDatabase.h"
#include "ui/GalleryModel.h"

#include <QDebug>

void AppController::applyFilter(const QString& category, int gameId,
                                NavigationState::Persist persist)
{
    m_category = category;
    m_gameId = gameId;
    m_gallery->setFilter(m_category, m_gameId);
    if (persist == NavigationState::Persist::Yes)
        m_navigation.rememberGalleryFilter(m_category, m_gameId);
    emit filterChanged();
}

void AppController::setCategory(const QString& category)
{
    applyFilter(category, -1, NavigationState::Persist::Yes);
}

void AppController::setGame(int gameId)
{
    applyFilter(QStringLiteral("all"), gameId, NavigationState::Persist::Yes);
}

void AppController::setGameCategory(const QString& category, int gameId)
{
    applyFilter(category, gameId, NavigationState::Persist::Yes);
}

void AppController::setGameCategoryTransient(const QString& category, int gameId)
{
    applyFilter(category, gameId, NavigationState::Persist::No);
}

QList<int> AppController::knownGameIds() const
{
    QList<int> ids;
    const auto entries = m_db->listGames();
    ids.reserve(entries.size());
    for (const GameEntry& g : entries)
        ids.append(g.id);
    return ids;
}

// The saved filter can only be trusted once the first scan has published the
// library: restoring it earlier would silently drop a valid game id just
// because its row was not read yet.
void AppController::restoreGalleryFilter()
{
    const NavigationState::GalleryFilter saved = m_navigation.galleryFilter(knownGameIds());
    qInfo() << "Navigation: restored view — page" << m_navigation.page()
            << "settings category" << m_navigation.settingsCategory()
            << "gallery filter" << saved.category << "game" << saved.gameId;
    if (saved.category == m_category && saved.gameId == m_gameId)
        return;
    applyFilter(saved.category, saved.gameId, NavigationState::Persist::No);
}
