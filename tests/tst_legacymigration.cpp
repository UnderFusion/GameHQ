#include "config/LegacyMigration.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

// aud3-f14: the library database is adopted from its former names by a
// rename. A rename that failed used to be ignored: GameHQ then opened (and so
// created) an empty gamehq.db, and because that file now existed the old
// library was never picked up again.
class LegacyMigrationTest : public QObject
{
    Q_OBJECT

    static void write(const QString& path, const QByteArray& data)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(data);
    }

    static QByteArray read(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private slots:
    void adoptsTheLegacyDatabaseWithItsSidecars()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString current = dir.filePath("gamehq.db");
        const QString legacy = dir.filePath("playhq.db");
        write(legacy, "db");
        write(legacy + "-wal", "wal");

        QCOMPARE(LegacyMigration::adoptFile(current, {dir.filePath("saveplay.db"), legacy}), current);
        QCOMPARE(read(current), QByteArray("db"));
        QCOMPARE(read(current + "-wal"), QByteArray("wal"));
        QVERIFY(!QFile::exists(legacy));
        QVERIFY(!QFile::exists(legacy + "-wal"));
    }

    void aLockedLegacyDatabaseIsUsedInPlace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString current = dir.filePath("gamehq.db");
        const QString legacy = dir.filePath("saveplay.db");
        write(legacy, "db");
        write(legacy + "-journal", "journal");

        // Another process holds the database without delete sharing, as a
        // still-running old version would: the rename must fail.
        const std::wstring native = QDir::toNativeSeparators(legacy).toStdWString();
        HANDLE lock = CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        QVERIFY(lock != INVALID_HANDLE_VALUE);
        const QString chosen = LegacyMigration::adoptFile(current, {legacy});
        CloseHandle(lock);

        QCOMPARE(chosen, legacy);
        QVERIFY(!QFile::exists(current));
        // The half-moved journal went back next to its database.
        QCOMPARE(read(legacy + "-journal"), QByteArray("journal"));
        QVERIFY(!QFile::exists(current + "-journal"));
    }

    void anExistingDatabaseIsNeverReplaced()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString current = dir.filePath("gamehq.db");
        write(current, "new");
        write(dir.filePath("playhq.db"), "old");
        QCOMPARE(LegacyMigration::adoptFile(current, {dir.filePath("playhq.db")}), current);
        QCOMPARE(read(current), QByteArray("new"));
        QCOMPARE(read(dir.filePath("playhq.db")), QByteArray("old"));
    }
};

QTEST_GUILESS_MAIN(LegacyMigrationTest)
#include "tst_legacymigration.moc"
