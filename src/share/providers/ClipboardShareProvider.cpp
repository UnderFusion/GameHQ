#include "share/providers/ClipboardShareProvider.h"

#include "localization/NativeText.h"

#include <QClipboard>
#include <QFuture>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QPromise>
#include <QThreadPool>
#include <QUrl>

#include <memory>

namespace share
{

ClipboardShareProvider::ClipboardShareProvider(QObject* parent)
    : Provider(parent)
{
}

QString ClipboardShareProvider::displayName() const
{
    return NativeText::get(
        //: Share destination that copies the chosen screenshot or clip to the clipboard.
        //% "Copy to clipboard"
        QT_TRID_NOOP("gamehq.share.provider.clipboard"), "Copy to clipboard");
}

void ClipboardShareProvider::requestTargets(const QString& queryId, const Request& request,
                                            const QString& query)
{
    Q_UNUSED(request);
    Q_UNUSED(query);
    Target t;
    t.id = QStringLiteral("clipboard");
    t.kind = TargetKind::External;
    t.displayName = displayName();
    emit targetsReady(queryId, { t }, {});
}

namespace
{
// The clipboard is GUI-thread only; `image` may be null (a clip, or a file
// that does not decode), then only the file goes on the clipboard.
bool putOnClipboard(const QString& filePath, const QImage& image)
{
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (!clipboard)
        return false;
    auto* mime = new QMimeData;
    mime->setUrls({ QUrl::fromLocalFile(filePath) });
    if (!image.isNull())
        mime->setImageData(image);
    clipboard->setMimeData(mime);   // takes ownership
    return true;
}
} // namespace

bool ClipboardShareProvider::copyCapture(const Request& request)
{
    // Synchronous, for providers that paste right after it (Discord Desktop).
    const QImage image = request.mediaKind() == MediaKind::Image
        ? QImage(request.filePath()) : QImage();
    return putOnClipboard(request.filePath(), image);
}

void ClipboardShareProvider::start(const Job& job, const Request& request, const Target& target)
{
    Q_UNUSED(target);
    const QString jobId = job.id;
    const QString filePath = request.filePath();
    auto finish = [this, jobId, filePath](const QImage& image) {
        Result r;
        r.jobId = jobId;
        if (putOnClipboard(filePath, image)) {
            r.outcome = Outcome::Copied;
        } else {
            r.outcome = Outcome::Failed;
            r.errorCode = QStringLiteral("clipboard_unavailable");
        }
        emit jobFinished(r);
    };
    if (request.mediaKind() != MediaKind::Image || !QGuiApplication::clipboard()) {
        finish(QImage());
        return;
    }
    // Decoding a full-size screenshot (a 4K/8K PNG takes tens to hundreds of
    // ms) used to run here on the GUI thread (aud3-p4). QImage decoding is
    // thread-safe, so it runs on the pool; only the clipboard write comes back.
    // The continuation is bound to `this`: if the provider is destroyed first,
    // Qt cancels it instead of calling into a dead object.
    auto promise = std::make_shared<QPromise<QImage>>();
    QFuture<QImage> decoded = promise->future();
    promise->start();
    QThreadPool::globalInstance()->start([promise, filePath] {
        promise->addResult(QImage(filePath));
        promise->finish();
    });
    decoded.then(this, [finish](const QImage& image) { finish(image); });
}

} // namespace share
