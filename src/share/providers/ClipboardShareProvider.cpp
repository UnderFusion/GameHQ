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
#include <utility>

namespace share
{

ClipboardShareProvider::ClipboardShareProvider(QObject* parent)
    : Provider(parent)
{
}

ClipboardShareProvider::ClipboardShareProvider(Decoder decoder, ClipboardWriter writer,
                                               QObject* parent)
    : Provider(parent)
    , m_decoder(std::move(decoder))
    , m_writer(std::move(writer))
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

QFuture<QImage> decodeOnPool(const QString& filePath)
{
    auto promise = std::make_shared<QPromise<QImage>>();
    QFuture<QImage> decoded = promise->future();
    promise->start();
    QThreadPool::globalInstance()->start([promise, filePath] {
        promise->addResult(QImage(filePath));
        promise->finish();
    });
    return decoded;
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
    auto pending = std::make_shared<PendingJob>();
    // A repeated job id invalidates the earlier job, so only the latest one
    // can ever write.
    if (const auto previous = m_pending.value(jobId))
        previous->cancelled = true;
    m_pending.insert(jobId, pending);

    auto finish = [this, jobId, filePath, pending](const QImage& image) {
        const auto it = m_pending.find(jobId);
        const bool current = it != m_pending.end() && it.value() == pending;
        if (current)
            m_pending.remove(jobId);
        // Cancelled (or superseded) before the write: never touch the clipboard
        // and do not report a result (Provider contract: cancel came first).
        if (!current || pending->cancelled)
            return;
        Result r;
        r.jobId = jobId;
        const bool written = m_writer ? m_writer(filePath, image)
                                      : putOnClipboard(filePath, image);
        if (written) {
            r.outcome = Outcome::Copied;
        } else {
            r.outcome = Outcome::Failed;
            r.errorCode = QStringLiteral("clipboard_unavailable");
        }
        emit jobFinished(r);
    };
    const bool clipboardAvailable = m_writer ? true : QGuiApplication::clipboard() != nullptr;
    if (request.mediaKind() != MediaKind::Image || !clipboardAvailable) {
        finish(QImage());
        return;
    }
    // Decoding a full-size screenshot (a 4K/8K PNG takes tens to hundreds of
    // ms) used to run here on the GUI thread (aud3-p4). QImage decoding is
    // thread-safe, so it runs on the pool; only the clipboard write comes back.
    // The continuation is bound to `this`: if the provider is destroyed first,
    // Qt cancels it instead of calling into a dead object.
    const Decoder decode = m_decoder ? m_decoder : Decoder(decodeOnPool);
    QFuture<QImage> decoded = decode(filePath);
    decoded.then(this, [finish](const QImage& image) { finish(image); });
}

void ClipboardShareProvider::cancel(const QString& jobId)
{
    const auto it = m_pending.find(jobId);
    if (it == m_pending.end())
        return;
    (*it)->cancelled = true;
    m_pending.remove(jobId);
}

} // namespace share
