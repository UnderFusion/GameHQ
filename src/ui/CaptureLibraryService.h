#pragma once

#include "storage/CaptureDatabase.h"
#include "storage/ThumbnailScheduler.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

class GalleryModel;

// What a delete request actually did. Deleting a capture touches two stores —
// the media file on disk and the library row — so a single bool cannot tell a
// real failure from an already-absent file, nor a clean removal from a file
// that is gone while its row survived.
struct CaptureDeletionResult
{
    int requested = 0;
    int removed = 0;        // library rows actually tombstoned
    int failed = 0;         // nothing removed; row and thumbnail kept
    int inconsistent = 0;   // media gone but the row could not be tombstoned
    int keptImported = 0;   // imported original: file and row deliberately left alone

    // The library changed, so views and game lists must be refreshed.
    bool libraryChanged() const { return removed > 0; }
    // Every requested item left the library.
    bool allRemoved() const { return requested > 0 && removed == requested; }
};

// What a commit request actually did. Writing a capture also touches two
// stores, so "the encoder finished" is not the same claim as "it is in the
// library": a rejected insert leaves a real file on disk that no gallery will
// ever show. Saying "saved" there sends the user looking for a thumbnail that
// does not exist.
enum class CaptureCommitOutcome
{
    Indexed,     // media on disk and a library row for it
    MediaOnly,   // media on disk, but no library row
    Failed,      // no library row and the media is not on disk either
};

// Filesystem seam. Production passes the QFile-backed default; tests inject
// deterministic failures instead of racing real Windows file locks. Capture
// media only ever goes to the Recycle Bin (trash); remove is for GameHQ's own
// regenerable thumbnails.
struct CaptureFileOps
{
    std::function<bool(const QString&)> exists;
    std::function<bool(const QString&)> remove;
    std::function<bool(const QString&)> trash;

    static CaptureFileOps systemOps();
};

class CaptureLibraryService
{
public:
    // thumbnails: the scheduler for screenshot previews; null uses one on the
    // application's thumbnail cache.
    CaptureLibraryService(CaptureDatabase* db, GalleryModel* gallery, GalleryModel* overlayGallery,
                          CaptureFileOps fileOps = CaptureFileOps::systemOps(),
                          std::unique_ptr<ThumbnailScheduler> thumbnails = {});
    ~CaptureLibraryService();
    ThumbnailScheduler* thumbnails() const { return m_thumbnails.get(); }

    CaptureDeletionResult deleteCapture(GalleryModel* model, int row);
    CaptureDeletionResult deleteCaptures(GalleryModel* model, const QVariantList& rows);
    void deleteConfirmed(QVariantList targets, std::function<void(CaptureDeletionResult)> finished);
    void openCapture(GalleryModel* model, int row) const;
    void showInFolder(GalleryModel* model, int row) const;

    CaptureCommitOutcome commitCapture(const QString& filePath, const QString& type,
                                       const QString& gameName,
                                       const QString& executablePath = QString());
    CaptureCommitOutcome commitClip(const QString& filePath, const QString& gameName,
                                    const QString& thumbnailPath,
                                    const QString& executablePath = QString());

private:
    enum class ItemOutcome {
        Removed,       // media handled and row tombstoned
        MediaFailed,   // media still on disk; row untouched
        DbFailed,      // media was already absent and the row survived
        Inconsistent,  // media deleted but the row survived
        KeptImported,  // not a GameHQ capture: nothing touched
    };

    ItemOutcome deleteItem(int id, const QString& file, const QString& thumb,
                           const QString& source);
    std::optional<CaptureRecord> confirmedCapture(const QVariantMap& target) const;
    static void count(ItemOutcome outcome, CaptureDeletionResult& result);
    CaptureCommitOutcome commitOutcome(int insertedId, const QString& filePath) const;
    void refreshGalleries();
    void addToGalleries(int captureId);
    int insertCommitted(const QString& filePath, const QString& type, const QString& gameName,
                        const QString& executablePath, const QString& thumbnailPath);

    CaptureDatabase* m_db;
    GalleryModel* m_gallery;
    GalleryModel* m_overlayGallery;
    CaptureFileOps m_fileOps;
    std::unique_ptr<ThumbnailScheduler> m_thumbnails;
    QObject m_deleteJobs;
};
