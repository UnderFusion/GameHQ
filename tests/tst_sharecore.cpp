#include "share/ShareProvider.h"
#include "share/ShareProviderRegistry.h"
#include "config/ConfigManager.h"
#include "share/ShareService.h"
#include "share/providers/ClipboardShareProvider.h"

#include <QCoreApplication>
#include <QFile>
#include <QPromise>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>
#include <utility>

using namespace share;

// Share Platform core (t9): the rules every provider inherits. The fake
// provider is deliberately misbehaving where a real one might be (late
// results, Sent without direct-send, silence) so the service's guarantees are
// what is under test: right file, right target, no false Sent, no duplicate.
class FakeProvider : public Provider
{
    Q_OBJECT
public:
    FakeProvider(QString id, Capabilities caps, QObject* parent = nullptr)
        : Provider(parent), m_id(std::move(id)), m_caps(caps) {}

    QString id() const override { return m_id; }
    QString displayName() const override { return m_id; }
    Capabilities capabilities() const override { return m_caps; }
    AuthState authState() const override { return auth; }
    Availability availability() const override { return availabilityValue; }
    int jobTimeoutMs() const override { return timeoutMs; }
    int targetsTimeoutMs() const override { return targetsLimitMs; }
    bool userToggleable() const override { return toggleable; }

    void requestTargets(const QString& queryId, const Request&, const QString&) override
    {
        lastQueryId = queryId;
        if (answerTargets)
            emit targetsReady(queryId, targets, {});
    }
    void start(const Job& job, const Request& request, const Target& target) override
    {
        startedJob = job;
        startedFile = request.filePath();
        startedTarget = target.id;
        ++starts;
        if (finishWith) {
            Result r;
            r.jobId = job.id;
            r.outcome = *finishWith;
            r.errorCode = errorCode;
            emit jobFinished(r);
        }
    }
    void cancel(const QString& jobId) override { cancelled.append(jobId); }

    void finish(Outcome outcome, const QString& jobId = QString())
    {
        Result r;
        r.jobId = jobId.isEmpty() ? startedJob.id : jobId;
        r.outcome = outcome;
        emit jobFinished(r);
    }

    QString m_id;
    Capabilities m_caps;
    AuthState auth = AuthState::NotRequired;
    Availability availabilityValue = Availability::Available;
    int timeoutMs = 120000;
    int targetsLimitMs = 15000;
    bool toggleable = true;
    bool answerTargets = true;
    std::optional<Outcome> finishWith;
    QString errorCode;
    QVector<Target> targets;
    QString lastQueryId;
    Job startedJob;
    QString startedFile;
    QString startedTarget;
    int starts = 0;
    QStringList cancelled;
};

// Deterministic decoder for ClipboardShareProvider: every start() gets a
// promise the test completes when it chooses, so completion order is exact.
class DelayedDecoder
{
public:
    QFuture<QImage> operator()(const QString& path)
    {
        auto promise = std::make_shared<QPromise<QImage>>();
        QFuture<QImage> future = promise->future();
        promise->start();
        pending.insert(path, promise);
        return future;
    }

    bool contains(const QString& path) const { return pending.contains(path); }

    bool finish(const QString& path)
    {
        const auto promise = pending.take(path);
        if (!promise)
            return false;
        promise->addResult(QImage(2, 2, QImage::Format_ARGB32));
        promise->finish();
        return true;
    }

    QHash<QString, std::shared_ptr<QPromise<QImage>>> pending;
};

// Short watchdog so the service timeout path can be exercised in the suite.
class QuickClipboardProvider : public ClipboardShareProvider
{
public:
    QuickClipboardProvider(ClipboardShareProvider::Decoder decoder,
                           ClipboardShareProvider::ClipboardWriter writer)
        : ClipboardShareProvider(std::move(decoder), std::move(writer))
    {
    }
    int jobTimeoutMs() const override { return 1000; }
};

class TestShareCore : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;

    QString writeFile(const QString& name, const QByteArray& bytes = "data")
    {
        const QString path = m_dir.filePath(name);
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
        return path;
    }

    static Target target(const QString& id, Capabilities caps = {})
    {
        Target t;
        t.id = id;
        t.kind = TargetKind::Contact;
        t.displayName = id;
        t.capabilities = caps;
        return t;
    }

    // Opens a session for `file` and loads the provider's targets.
    static void ready(Service& s, FakeProvider& p, const QString& file)
    {
        QVERIFY(s.open(file));
        QVERIFY(s.requestTargets(p.id()));
    }

private slots:
    void requestValidation()
    {
        Request::Error e;
        QVERIFY(!Request::fromCapture(QString(), {}, &e).isValid());
        QCOMPARE(e, Request::Error::EmptyPath);
        QVERIFY(!Request::fromCapture(m_dir.filePath("nope.png"), {}, &e).isValid());
        QCOMPARE(e, Request::Error::NotFound);
        QVERIFY(!Request::fromCapture(m_dir.path(), {}, &e).isValid());
        QCOMPARE(e, Request::Error::NotAFile);
        QVERIFY(!Request::fromCapture(writeFile("a.txt"), {}, &e).isValid());
        QCOMPARE(e, Request::Error::UnsupportedType);
        QVERIFY(!Request::fromCapture(writeFile("empty.png", QByteArray()), {}, &e).isValid());
        QCOMPARE(e, Request::Error::Empty);

        const Request img = Request::fromCapture(writeFile("shot.JPG"), QStringLiteral("Game"), &e);
        QVERIFY(img.isValid());
        QCOMPARE(img.mediaKind(), MediaKind::Image);
        QCOMPARE(img.mimeType(), QStringLiteral("image/jpeg"));
        const Request clip = Request::fromCapture(writeFile("clip.mp4"), {}, &e);
        QCOMPARE(clip.mediaKind(), MediaKind::Video);
        QCOMPARE(clip.requiredCapability(), Capability::Video);
    }

    void registryRejectsBadAndDuplicateIds()
    {
        ProviderRegistry reg;
        FakeProvider bad(QStringLiteral("Bad Id"), Capability::Image);
        FakeProvider a(QStringLiteral("telegram.desktop"), Capability::Image);
        FakeProvider dup(QStringLiteral("telegram.desktop"), Capability::Video);
        QCOMPARE(reg.add(nullptr), ProviderRegistry::AddError::NullProvider);
        QCOMPARE(reg.add(&bad), ProviderRegistry::AddError::InvalidId);
        QCOMPARE(reg.add(&a), ProviderRegistry::AddError::None);
        QCOMPARE(reg.add(&dup), ProviderRegistry::AddError::DuplicateId);
        QCOMPARE(reg.providers().size(), 1);
        {
            FakeProvider temp(QStringLiteral("temp"), Capability::Image);
            QCOMPARE(reg.add(&temp), ProviderRegistry::AddError::None);
            QCOMPARE(reg.providers().size(), 2);
        }
        QCOMPARE(reg.providers().size(), 1);   // destroyed provider drops out
    }

    void providersAreFilteredByMedia()
    {
        Service s;
        FakeProvider images(QStringLiteral("images"), Capability::Image | Capability::ExternalHandoff);
        FakeProvider videos(QStringLiteral("videos"), Capability::Video | Capability::ExternalHandoff);
        s.registry()->add(&images);
        s.registry()->add(&videos);
        QVERIFY(s.open(writeFile("p.png")));
        const QVariantList list = s.providers();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.first().toMap().value("id").toString(), QStringLiteral("images"));
    }

    void targetsFilterStaleAndWrongMedia()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.answerTargets = false;
        s.registry()->add(&p);
        QVERIFY(s.open(writeFile("t.png")));
        QVERIFY(s.requestTargets("prov"));
        const QString staleQuery = p.lastQueryId;
        QVERIFY(s.requestTargets("prov", "second"));
        // The answer to the superseded query must not populate the list.
        emit p.targetsReady(staleQuery, { target("stale") }, {});
        QVERIFY(s.targets().isEmpty());
        QVERIFY(s.targetsLoading());
        emit p.targetsReady(p.lastQueryId,
                            { target("ok", Capability::Image), target("videoOnly", Capability::Video),
                              target("any") }, {});
        QCOMPARE(s.targets().size(), 2);
        QCOMPARE(s.share("prov", "videoOnly"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("unknown_target"));
        QCOMPARE(s.share("prov", "stale"), QString());
        QCOMPARE(p.starts, 0);
    }

    void silentTargetQueryTimesOutAndCanBeRetried()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("a") };
        p.answerTargets = false;
        p.targetsLimitMs = 50;
        s.registry()->add(&p);
        ready(s, p, writeFile("wait.png"));
        QVERIFY(s.targetsLoading());
        const QString lost = p.lastQueryId;
        QTRY_VERIFY(!s.targetsLoading());
        QCOMPARE(s.lastError(), QStringLiteral("timeout"));
        emit p.targetsReady(lost, p.targets, {});   // too late: the query is over
        QVERIFY(s.targets().isEmpty());

        p.answerTargets = true;
        QVERIFY(s.requestTargets("prov"));
        QCOMPARE(s.targets().size(), 1);
        QTest::qWait(120);                          // an answered query has no timer left
        QCOMPARE(s.lastError(), QString());

        p.answerTargets = false;
        QVERIFY(s.requestTargets("prov"));
        QVERIFY(s.close());
        QTest::qWait(120);                          // neither has a closed session
        QCOMPARE(s.lastError(), QString());
    }

    void deliveryHistoryIsBounded()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        for (int i = 0; i < 257; ++i)
            p.targets.append(target(QStringLiteral("t%1").arg(i)));
        p.finishWith = Outcome::Sent;
        s.registry()->add(&p);
        const QString file = writeFile("many.png");
        ready(s, p, file);
        for (const Target& t : p.targets)
            QVERIFY(!s.share("prov", t.id).isEmpty());
        QVERIFY(s.close());
        ready(s, p, file);
        QCOMPARE(s.share("prov", "t1"), QString());   // survives closing the window
        QCOMPARE(s.lastError(), QStringLiteral("resend_needs_confirmation"));
        QVERIFY(!s.share("prov", "t0").isEmpty());    // only the oldest was dropped
    }

    void sentOnlyWithDirectSendAndCorrectFile()
    {
        Service s;
        FakeProvider handoff(QStringLiteral("handoff"), Capability::Image | Capability::ExternalHandoff);
        handoff.targets = { target("app") };
        handoff.finishWith = Outcome::Sent;   // lying provider
        s.registry()->add(&handoff);
        const QString file = writeFile("h.png");
        ready(s, handoff, file);
        QVERIFY(!s.share("handoff", "app").isEmpty());
        QCOMPARE(handoff.startedFile, QFileInfo(file).absoluteFilePath());
        QCOMPARE(handoff.startedTarget, QStringLiteral("app"));
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("handed_off"));

        FakeProvider direct(QStringLiteral("direct"), Capability::Image | Capability::DirectSend);
        direct.targets = { target("friend") };
        direct.finishWith = Outcome::Sent;
        s.registry()->add(&direct);
        QVERIFY(s.requestTargets("direct"));
        QVERIFY(!s.share("direct", "friend").isEmpty());
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("sent"));
    }

    void duplicateSendNeedsConfirmation()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("friend") };
        p.finishWith = Outcome::Sent;
        s.registry()->add(&p);
        ready(s, p, writeFile("d.png"));
        QVERIFY(!s.share("prov", "friend").isEmpty());
        QCOMPARE(s.share("prov", "friend"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("resend_needs_confirmation"));
        QCOMPARE(p.starts, 1);
        p.finishWith = Outcome::Failed;
        QVERIFY(!s.share("prov", "friend", true).isEmpty());
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("failed"));
        QCOMPARE(s.share("prov", "friend"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("resend_needs_confirmation"));
        QCOMPARE(p.starts, 2);
    }

    void busyAndLateResults()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("a"), target("b") };
        s.registry()->add(&p);
        ready(s, p, writeFile("b.png"));
        const QString job = s.share("prov", "a");
        QVERIFY(!job.isEmpty());
        QVERIFY(s.busy());
        QCOMPARE(s.share("prov", "b"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("busy"));
        QVERIFY(!s.close());
        p.finish(Outcome::Sent, QStringLiteral("some-other-job"));
        QVERIFY(s.busy());
        p.finish(Outcome::Failed);
        QVERIFY(!s.busy());
        p.finish(Outcome::Sent);   // late duplicate result: ignored
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("failed"));
    }

    void changedFileIsNeverSent()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("a") };
        s.registry()->add(&p);
        const QString file = writeFile("c.png", "one");
        ready(s, p, file);
        writeFile("c.png", "replaced content");
        QCOMPARE(s.share("prov", "a"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("capture_changed"));
        QCOMPARE(p.starts, 0);
    }

    void accountAndAvailabilityGates()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend
                                             | Capability::RequiresAccount);
        p.targets = { target("a") };
        p.auth = AuthState::Connected;
        s.registry()->add(&p);
        ready(s, p, writeFile("g.png"));
        p.auth = AuthState::Disconnected;
        QCOMPARE(s.share("prov", "a"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("not_connected"));
        p.auth = AuthState::Connected;
        p.availabilityValue = Availability::NotInstalled;
        QCOMPARE(s.share("prov", "a"), QString());
        QCOMPARE(s.lastError(), QStringLiteral("unavailable"));
        QCOMPARE(p.starts, 0);
    }

    void silenceEndsUnconfirmedAndCancelRules()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("a") };
        p.timeoutMs = 1000;
        s.registry()->add(&p);
        ready(s, p, writeFile("s.png"));
        QSignalSpy finished(&s, &Service::finished);
        const QString job = s.share("prov", "a");
        emit p.jobProgress(job, JobState::Transferring, 0.5);
        s.cancel();   // data in flight: must wait for the provider
        QVERIFY(s.busy());
        QVERIFY(finished.wait(3000));
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("unconfirmed"));
        QCOMPARE(s.lastResult().value("errorCode").toString(), QStringLiteral("timeout"));
        QVERIFY(p.cancelled.contains(job));

        // Nothing left GameHQ yet: cancel ends it immediately.
        const QString second = s.share("prov", "a", true);
        s.cancel();
        QVERIFY(!s.busy());
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("cancelled"));
        QVERIFY(p.cancelled.contains(second));
    }

    void errorCodesCannotCarrySecrets()
    {
        Service s;
        FakeProvider p(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p.targets = { target("a") };
        p.finishWith = Outcome::Failed;
        p.errorCode = QStringLiteral("https://discord.com/api/webhooks/123/SECRET");
        s.registry()->add(&p);
        ready(s, p, writeFile("e.png"));
        s.share("prov", "a");
        QCOMPARE(s.lastResult().value("errorCode").toString(), QStringLiteral("provider_error"));
    }

    // t21: switches hide a provider without touching what it stores.
    void enablementHidesProvidersButKeepsThem()
    {
        QTemporaryDir cfgDir;
        ConfigManager config(cfgDir.filePath("config.json"));
        Service s;
        s.setConfig(&config);
        FakeProvider a(QStringLiteral("a.one"), Capability::Image | Capability::DirectSend);
        FakeProvider b(QStringLiteral("b.two"), Capability::Image | Capability::DirectSend);
        FakeProvider always(QStringLiteral("always"), Capability::Image | Capability::DirectSend);
        always.toggleable = false;
        a.targets = { target("t") };
        s.registry()->add(&a);
        s.registry()->add(&b);
        s.registry()->add(&always);
        QVERIFY(s.sharingEnabled());
        QCOMPARE(s.providerSettings().size(), 2);   // "always" has no switch
        QVERIFY(s.open(writeFile("e.png")));
        QCOMPARE(s.providers().size(), 3);

        QSignalSpy providersSpy(&s, &Service::providersChanged);
        s.setProviderEnabled(QStringLiteral("a.one"), false);
        QVERIFY(providersSpy.count() >= 1);
        QVERIFY(!s.providerEnabled(QStringLiteral("a.one")));
        QCOMPARE(s.providers().size(), 2);
        QVERIFY(s.registry()->find(QStringLiteral("a.one")));   // kept, only hidden
        QVERIFY(!s.requestTargets(QStringLiteral("a.one")));
        QCOMPARE(s.lastError(), QStringLiteral("provider_disabled"));
        QVERIFY(s.share(QStringLiteral("a.one"), QStringLiteral("t")).isEmpty());
        QCOMPARE(s.lastError(), QStringLiteral("provider_disabled"));
        const QVariantList rows = s.providerSettings();
        QVERIFY(!rows.first().toMap().value("enabled").toBool());

        s.setProviderEnabled(QStringLiteral("a.one"), true);
        QCOMPARE(s.providers().size(), 3);
        QVERIFY(s.requestTargets(QStringLiteral("a.one")));

        // The always-on provider ignores its own key.
        s.setProviderEnabled(QStringLiteral("always"), false);
        QVERIFY(s.providerEnabled(QStringLiteral("always")));

        // Master switch: no new session, every provider hidden.
        s.close();
        s.setSharingEnabled(false);
        QVERIFY(!s.sharingEnabled());
        QVERIFY(!s.open(writeFile("m.png")));
        QCOMPARE(s.lastError(), QStringLiteral("sharing_disabled"));
        QVERIFY(!s.providerEnabled(QStringLiteral("always")));
        s.setSharingEnabled(true);
        QVERIFY(s.open(writeFile("m.png")));

        // Reset all restores the defaults: everything back on.
        s.setProviderEnabled(QStringLiteral("b.two"), false);
        config.resetAll();
        QVERIFY(s.providerEnabled(QStringLiteral("b.two")));
    }

    void providerRemovedMidJob()
    {
        Service s;
        auto p = std::make_unique<FakeProvider>(QStringLiteral("prov"), Capability::Image | Capability::DirectSend);
        p->targets = { target("a") };
        s.registry()->add(p.get());
        ready(s, *p, writeFile("r.png"));
        const QString job = s.share("prov", "a");
        emit p->jobProgress(job, JobState::Transferring, 0.1);
        p.reset();
        QVERIFY(!s.busy());
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("unconfirmed"));
        QCOMPARE(s.lastResult().value("errorCode").toString(), QStringLiteral("provider_lost"));
    }

    void clipboardCancelledDecodeNeverWrites()
    {
        DelayedDecoder decoder;
        QStringList writes;
        ClipboardShareProvider provider(
            [&decoder](const QString& path) { return decoder(path); },
            [&writes](const QString& path, const QImage&) {
                writes.append(path);
                return true;
            });
        QSignalSpy finished(&provider, &Provider::jobFinished);
        Request::Error error = Request::Error::None;
        const Request a = Request::fromCapture(writeFile("late-a.png"), {}, &error);
        QVERIFY(a.isValid());
        const Request b = Request::fromCapture(writeFile("late-b.png"), {}, &error);
        QVERIFY(b.isValid());
        Job jobA;
        jobA.id = QStringLiteral("job-a");
        Job jobB;
        jobB.id = QStringLiteral("job-b");
        Target t;
        t.id = QStringLiteral("clipboard");
        t.kind = TargetKind::External;

        provider.start(jobA, a, t);
        provider.start(jobB, b, t);
        QVERIFY(decoder.contains(a.filePath()));
        QVERIFY(decoder.contains(b.filePath()));
        provider.cancel(jobA.id);

        // B completes first and is copied.
        QVERIFY(decoder.finish(b.filePath()));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).value<Result>().jobId, jobB.id);
        QCOMPARE(finished.at(0).at(0).value<Result>().outcome, Outcome::Copied);
        QCOMPARE(writes, QStringList{ b.filePath() });

        // A finishes later: the cancelled decode must not overwrite the clipboard.
        QVERIFY(decoder.finish(a.filePath()));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(writes, QStringList{ b.filePath() });
        QCOMPARE(finished.count(), 1);
    }

    void clipboardTimeoutNeverWrites()
    {
        DelayedDecoder decoder;
        QStringList writes;
        QuickClipboardProvider provider(
            [&decoder](const QString& path) { return decoder(path); },
            [&writes](const QString& path, const QImage&) {
                writes.append(path);
                return true;
            });
        Service s;
        s.registry()->add(&provider);
        const QString file = writeFile("timeout.png");
        QVERIFY(s.open(file));
        QVERIFY(s.requestTargets(provider.id()));
        QSignalSpy finished(&s, &Service::finished);
        const QString job = s.share(provider.id(), QStringLiteral("clipboard"));
        QVERIFY(!job.isEmpty());
        QVERIFY(decoder.contains(file));
        QVERIFY(writes.isEmpty());

        QVERIFY(finished.wait(3000));
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("unconfirmed"));
        QCOMPARE(s.lastResult().value("errorCode").toString(), QStringLiteral("timeout"));

        // The decode finishes after the watchdog cancelled it: no clipboard change.
        QVERIFY(decoder.finish(file));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QVERIFY(writes.isEmpty());
        QCOMPARE(finished.count(), 1);
        QCOMPARE(s.lastResult().value("outcome").toString(), QStringLiteral("unconfirmed"));
    }

    void clipboardDestroyedProviderNeverWrites()
    {
        DelayedDecoder decoder;
        QStringList writes;
        Request::Error error = Request::Error::None;
        const Request image = Request::fromCapture(writeFile("gone.png"), {}, &error);
        QVERIFY(image.isValid());
        Job job;
        job.id = QStringLiteral("job-gone");
        Target t;
        t.id = QStringLiteral("clipboard");
        t.kind = TargetKind::External;
        {
            ClipboardShareProvider provider(
                [&decoder](const QString& path) { return decoder(path); },
                [&writes](const QString& path, const QImage&) {
                    writes.append(path);
                    return true;
                });
            provider.start(job, image, t);
            QVERIFY(decoder.contains(image.filePath()));
        }   // provider destroyed while the decode is still queued

        QVERIFY(decoder.finish(image.filePath()));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QVERIFY(writes.isEmpty());
    }

    void clipboardNormalSuccessAndVideoStaySynchronous()
    {
        DelayedDecoder decoder;
        QStringList writes;
        ClipboardShareProvider provider(
            [&decoder](const QString& path) { return decoder(path); },
            [&writes](const QString& path, const QImage& image) {
                writes.append(path + (image.isNull() ? QStringLiteral(":file")
                                                    : QStringLiteral(":image")));
                return true;
            });
        QSignalSpy finished(&provider, &Provider::jobFinished);
        Request::Error error = Request::Error::None;
        const Request image = Request::fromCapture(writeFile("ok.png"), {}, &error);
        QVERIFY(image.isValid());
        Job job;
        job.id = QStringLiteral("job-image");
        Target t;
        t.id = QStringLiteral("clipboard");
        t.kind = TargetKind::External;

        provider.start(job, image, t);
        QVERIFY(decoder.contains(image.filePath()));
        QVERIFY(writes.isEmpty());
        QVERIFY(decoder.finish(image.filePath()));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.at(0).at(0).value<Result>().outcome, Outcome::Copied);
        QCOMPARE(writes, QStringList{ image.filePath() + QStringLiteral(":image") });

        const Request video = Request::fromCapture(writeFile("clip.mp4"), {}, &error);
        QVERIFY(video.isValid());
        Job videoJob;
        videoJob.id = QStringLiteral("job-video");
        provider.start(videoJob, video, t);
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished.at(1).at(0).value<Result>().jobId, videoJob.id);
        QCOMPARE(finished.at(1).at(0).value<Result>().outcome, Outcome::Copied);
        QCOMPARE(writes, (QStringList{ image.filePath() + QStringLiteral(":image"),
                                       video.filePath() + QStringLiteral(":file") }));
    }
};

QTEST_MAIN(TestShareCore)
#include "tst_sharecore.moc"
