#pragma once

#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#include <atomic>
#include <memory>

namespace UpdateFileWork {
using Cancellation = std::shared_ptr<std::atomic_bool>;

inline QThreadPool& pool()
{
    static QThreadPool worker;
    static const bool configured = [] { worker.setMaxThreadCount(1); worker.setObjectName(QStringLiteral("GameHQ update files")); return true; }();
    Q_UNUSED(configured)
    return worker;
}

// Work only owns values. The callback runs on the receiver's thread and
// disappears with it. A cancelled attempt cannot complete a later attempt.
template<class Work, class Done>
void run(QObject* receiver, Cancellation cancelled, Work work, Done done)
{
    using Result = decltype(work());
    auto* watcher = new QFutureWatcher<Result>(receiver);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, receiver,
                     [watcher, cancelled, done = std::move(done)]() mutable {
        watcher->deleteLater();
        if (!cancelled->load() && watcher->future().resultCount())
            done(watcher->result());
    });
    QObject::connect(watcher, &QObject::destroyed, [cancelled] { cancelled->store(true); });
    QPromise<Result> promise;
    promise.start();
    watcher->setFuture(promise.future());
    pool().start([promise = std::move(promise), work = std::move(work), cancelled]() mutable {
        if (!cancelled->load())
            promise.addResult(work());
        promise.finish();
    });
}
}
