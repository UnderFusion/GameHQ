#include "ui/ReleaseNotesProvider.h"
#include "localization/LanguageManager.h"
#include "localization/LocaleRegistry.h"

#include <QTest>

class TestReleaseNotesProvider : public QObject
{
    Q_OBJECT

private slots:
    void reloadFollowsTheLanguage()
    {
        LocaleRegistry registry(false);
        QString error;
        QVERIFY2(registry.load(QStringLiteral(":/i18n/locales.json"), &error), qPrintable(error));
        LanguageManager languages(&registry);
        QVERIFY2(languages.initialize(QStringLiteral("en-US"), {}, &error), qPrintable(error));

        ReleaseNotesProvider notes(&languages);
        QCOMPARE(notes.locale(), QStringLiteral("en-US"));
        QCOMPARE(notes.title(), QStringLiteral("Release notes"));
        QVERIFY(!notes.version().isEmpty());
        QVERIFY(!notes.sections().isEmpty());
        QVERIFY(!notes.releases().isEmpty());
        const QString version = notes.version();

        languages.setRequestedLanguage(QStringLiteral("th-TH"));
        QCOMPARE(notes.locale(), QStringLiteral("en-US"));
        notes.reload();
        QCOMPARE(notes.locale(), QStringLiteral("th-TH"));
        QCOMPARE(notes.version(), version);
        QVERIFY(notes.title() != QStringLiteral("Release notes"));
    }
};

QTEST_GUILESS_MAIN(TestReleaseNotesProvider)
#include "tst_releasenotesprovider.moc"
