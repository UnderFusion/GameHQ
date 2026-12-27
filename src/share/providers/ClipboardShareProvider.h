#pragma once

#include "share/ShareProvider.h"

#include <QFuture>
#include <QHash>
#include <QImage>

#include <functional>
#include <memory>

namespace share
{

// Built-in, offline destination: puts the chosen capture on the Windows
// clipboard as a file (pastes into Explorer, Telegram, Discord...) and, for a
// screenshot, also as image data. Nothing leaves the PC, so the outcome is
// always `copied`, never `sent`.
class ClipboardShareProvider : public Provider
{
    Q_OBJECT
public:
    // Decoding runs off the GUI thread; the provider writes the result on its
    // own (GUI) thread.
    using Decoder = std::function<QFuture<QImage>(const QString&)>;
    using ClipboardWriter = std::function<bool(const QString&, const QImage&)>;

    explicit ClipboardShareProvider(QObject* parent = nullptr);
    // Injected decoder/writer for tests that hold a decode open and observe
    // the clipboard write without touching the real clipboard.
    ClipboardShareProvider(Decoder decoder, ClipboardWriter writer,
                           QObject* parent = nullptr);

    QString id() const override { return QStringLiteral("clipboard"); }
    QString displayName() const override;
    QString iconSource() const override { return QStringLiteral(""); }   // Segoe Fluent: Copy
    Capabilities capabilities() const override
    {
        return Capability::Image | Capability::Video;
    }
    int jobTimeoutMs() const override { return 10000; }

    void requestTargets(const QString& queryId, const Request& request,
                        const QString& query) override;
    // Returns at once; a screenshot is decoded on the thread pool and the
    // result (always `copied` unless there is no clipboard) follows by signal.
    void start(const Job& job, const Request& request, const Target& target) override;
    // Marks the queued decode of `jobId` invalid: when it finishes it will
    // neither write the clipboard nor report a result.
    void cancel(const QString& jobId) override;

    // Puts the capture on the clipboard (file, plus image data for a
    // screenshot). Shared with providers that hand the file to another app.
    // Synchronous: decodes a screenshot on the calling thread.
    static bool copyCapture(const Request& request);

private:
    struct PendingJob
    {
        bool cancelled = false;
    };

    Decoder m_decoder;
    ClipboardWriter m_writer;
    // Jobs whose decode is still in flight, GUI thread only.
    QHash<QString, std::shared_ptr<PendingJob>> m_pending;
};

} // namespace share
