#include "telegram/TdJsonTransport.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <atomic>
#include <chrono>
#include <thread>

// TdJsonTransport runs td_receive on its own thread. stop() used to ignore a
// timed-out wait and delete the still-running QThread (which aborts), while
// the worker kept using the destroyed transport. These tests script
// td_receive to return late.
namespace
{
std::atomic_bool g_block{ false };
std::atomic_bool g_release{ false };
std::atomic_bool g_inBlockedReceive{ false };
std::atomic_int g_receiveCalls{ 0 };
std::atomic_int g_createCalls{ 0 };
std::atomic_int g_sendCalls{ 0 };
std::atomic_int g_concurrentReceives{ 0 };
std::atomic_bool g_overlapSeen{ false };

const char kUpdate[] = "{\"@type\":\"updateOption\",\"name\":\"version\"}";

int fakeCreateClientId() { return ++g_createCalls; }
void fakeSend(int, const char*) { ++g_sendCalls; }
const char* fakeExecute(const char*) { return nullptr; }
std::atomic<QThread*> g_receiveThread{ nullptr };

const char* fakeReceive(double)
{
    // TDLib forbids concurrent td_receive calls; record any overlap.
    if (++g_concurrentReceives > 1)
        g_overlapSeen = true;
    g_receiveThread = QThread::currentThread();
    ++g_receiveCalls;
    if (g_block.load()) {
        g_inBlockedReceive = true;
        // A TDLib call that does not come back in time.
        for (int i = 0; i < 1000 && !g_release.load(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        g_inBlockedReceive = false;
        --g_concurrentReceives;
        return kUpdate;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    --g_concurrentReceives;
    return kUpdate;
}

telegram::TdJsonApi fakeApi()
{
    telegram::TdJsonApi api;
    api.createClientId = &fakeCreateClientId;
    api.send = &fakeSend;
    api.receive = &fakeReceive;
    api.execute = &fakeExecute;
    return api;
}
}

class TestTdJsonTransport : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        g_block = false;
        g_release = false;
        g_inBlockedReceive = false;
        g_receiveCalls = 0;
        g_createCalls = 0;
        g_sendCalls = 0;
        g_overlapSeen = false;
    }

    void deliversUpdatesOnTheOwnerThread()
    {
        telegram::TdJsonTransport transport(fakeApi());
        QThread* const owner = QThread::currentThread();
        bool onOwner = true;
        int received = 0;
        connect(&transport, &telegram::TdTransport::received, this, [&] {
            onOwner = onOwner && QThread::currentThread() == owner;
            ++received;
        });
        QVERIFY(transport.start());
        QTRY_VERIFY(received >= 2);
        QVERIFY(onOwner);
        transport.stop();
        transport.stop();   // idempotent
    }

    void aLateReceiveNeverOutlivesItsTransportUnsafely()
    {
        int received = 0;
        QPointer<QThread> worker;
        {
            auto transport = std::make_unique<telegram::TdJsonTransport>(fakeApi());
            connect(transport.get(), &telegram::TdTransport::received, this, [&] { ++received; });
            QVERIFY(transport->start());
            QTRY_VERIFY(received >= 1);
            g_block = true;
            QTRY_VERIFY(g_inBlockedReceive.load());
            // The worker is blocked, so its QThread is alive; watch it.
            worker = g_receiveThread.load();
            QVERIFY(worker);
            // stop() gives up after its bounded wait. It must neither delete
            // the running thread nor leave it pointing at this transport.
            transport.reset();
        }
        const int receivedAtDestruction = received;
        // Now the blocked call returns an update for a transport that is gone.
        g_block = false;
        g_release = true;
        QTRY_VERIFY(!g_inBlockedReceive.load());
        const int calls = g_receiveCalls.load();
        QTest::qWait(800);   // the worker exits instead of receiving again
        QCOMPARE(g_receiveCalls.load(), calls);
        QCOMPARE(received, receivedAtDestruction);
        // The abandoned thread is deleted once it ends, not leaked (aud3-f12).
        QTRY_VERIFY(worker.isNull());
    }

    // aud3-p4: stop() runs on the GUI thread and must not wait for a receive
    // that does not come back; the next transport must still not overlap it.
    void stopDoesNotWaitAndTheNextClientWaitsForTheOldReceive()
    {
        int receivedA = 0;
        QPointer<QThread> workerA;
        auto a = std::make_unique<telegram::TdJsonTransport>(fakeApi());
        connect(a.get(), &telegram::TdTransport::received, this, [&] { ++receivedA; });
        QVERIFY(a->start());
        QTRY_VERIFY(receivedA >= 1);
        g_block = true;
        QTRY_VERIFY(g_inBlockedReceive.load());
        workerA = g_receiveThread.load();

        QElapsedTimer timer;
        timer.start();
        a.reset();
        const int receivedAAtStop = receivedA;
        QVERIFY2(timer.elapsed() < 250, "stop() waited for a blocked td_receive");

        // A new client while the old receive is still in flight: it must not
        // be created (nor receive) until the old worker has left, and a
        // request sent meanwhile is held, not dropped.
        int receivedB = 0;
        telegram::TdJsonTransport b(fakeApi());
        connect(&b, &telegram::TdTransport::received, this, [&] { ++receivedB; });
        const int createsBefore = g_createCalls.load();
        const int sendsBefore = g_sendCalls.load();
        QVERIFY(b.start());
        b.send(QJsonObject{ { QStringLiteral("@type"), QStringLiteral("getMe") } });
        QTest::qWait(150);
        QCOMPARE(g_createCalls.load(), createsBefore);
        QCOMPARE(g_sendCalls.load(), sendsBefore);
        QCOMPARE(receivedB, 0);

        g_block = false;
        g_release = true;
        // getOption plus the queued request, once B owns the receive loop.
        QTRY_COMPARE(g_createCalls.load(), createsBefore + 1);
        QTRY_COMPARE(g_sendCalls.load(), sendsBefore + 2);
        QTRY_VERIFY(receivedB >= 1);
        QCOMPARE(receivedA, receivedAAtStop);   // A got nothing after its stop
        QTRY_VERIFY(workerA.isNull());
        b.stop();
        QVERIFY(!g_overlapSeen.load());
    }
};

QTEST_GUILESS_MAIN(TestTdJsonTransport)
#include "tst_tdjsontransport.moc"
