#pragma once

// The socket side of GameHQ's two same-user framed pipes (GameHQ.Local.v1 in
// LocalIntegrationServer, the Share Provider API in ExternalProviderHost).
// Each protocol keeps its own FrameDecoder (different payload types and
// validation); what they share is how bytes leave the socket:
//  - take only what the decoder still has room for, so the transport buffer
//    never holds more than the decoder may (the rest waits in the pipe, which
//    is the writer's backpressure);
//  - decode a bounded number of frames per turn, so one busy peer cannot hold
//    the GUI thread; valid traffic is never rejected for arriving faster than
//    it is handled;
//  - if frames or bytes remain, continue on a later turn, scheduled once.
// Header-only: the decoder is a template parameter.

#include <QByteArray>
#include <QList>
#include <QLocalSocket>
#include <QString>
#include <QTimer>
#include <QtGlobal>

#include <utility>

namespace integration
{
// Reads at most the decoder's free room from the socket and decodes at most
// maxFrames frames into messages. Updates the peak counters the diagnostics
// and tests read. Returns false (with error set) when the stream is broken
// and the peer must be dropped; the peak-messages counter is then unchanged.
template <typename Decoder, typename Message>
bool readBoundedFrames(QLocalSocket *socket, Decoder &decoder, qsizetype maxBufferedBytes,
                       int maxFrames, QList<Message> &messages, QString &error,
                       qsizetype &peakBufferedBytes, int &peakMessagesPerRead)
{
    const qsizetype room = maxBufferedBytes - decoder.bufferedBytes();
    const QByteArray incoming = room > 0
        ? socket->read(qMin<qint64>(socket->bytesAvailable(), room)) : QByteArray();
    peakBufferedBytes = qMax(peakBufferedBytes, decoder.bufferedBytes() + incoming.size());
    if (!decoder.append(incoming, messages, error, maxFrames))
        return false;
    peakMessagesPerRead = qMax(peakMessagesPerRead, int(messages.size()));
    return true;
}

// More already here? Continue next turn - once, however often we get here.
// readAgain runs on the socket's thread via a zero-timer bound to the socket,
// so it is dropped if the socket is destroyed first.
template <typename Decoder, typename ReadAgain>
void scheduleFrameDrain(QLocalSocket *socket, const Decoder &decoder, bool &drainScheduled,
                        ReadAgain &&readAgain)
{
    if (drainScheduled)
        return;
    if (decoder.hasCompleteFrame() || socket->bytesAvailable() > 0) {
        drainScheduled = true;
        QTimer::singleShot(0, socket, std::forward<ReadAgain>(readAgain));
    }
}
} // namespace integration
