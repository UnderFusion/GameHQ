#include "storage/GameIconCache.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <windows.h>

namespace {

// One RT_ICON frame: a 32 bpp DIB (XOR + AND mask) below 256 px, PNG at 256.
QByteArray iconFrame(const QImage& source)
{
    const QImage image = source.convertToFormat(QImage::Format_ARGB32);
    const int w = image.width();
    const int h = image.height();
    if (w >= 256) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return png;
    }
    BITMAPINFOHEADER header{};
    header.biSize = sizeof(header);
    header.biWidth = w;
    header.biHeight = h * 2;
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biCompression = BI_RGB;
    const int maskStride = ((w + 31) / 32) * 4;
    QByteArray data(reinterpret_cast<const char*>(&header), sizeof(header));
    for (int y = h - 1; y >= 0; --y)
        data.append(reinterpret_cast<const char*>(image.constScanLine(y)), w * 4);
    data.append(QByteArray(maskStride * h, '\0'));   // alpha decides; mask all opaque
    return data;
}

#pragma pack(push, 2)
struct GroupHeader { WORD reserved; WORD type; WORD count; };
struct GroupEntry {
    BYTE width; BYTE height; BYTE colours; BYTE reserved;
    WORD planes; WORD bitCount; DWORD bytes; WORD id;
};
#pragma pack(pop)

// A copy of this test executable whose only resources are the given icon
// frames: what the shell sees for a game shipping small icons only (#42).
QString writeExecutableWithIcons(const QTemporaryDir& dir, const QString& name,
                                 const QList<QImage>& frames)
{
    const QString path = QDir::toNativeSeparators(dir.filePath(name));
    if (!QFile::copy(QCoreApplication::applicationFilePath(), path))
        return {};
    HANDLE update = BeginUpdateResourceW(reinterpret_cast<LPCWSTR>(path.utf16()), TRUE);
    if (!update)
        return {};
    QByteArray group;
    const GroupHeader header{0, 1, WORD(frames.size())};
    group.append(reinterpret_cast<const char*>(&header), sizeof(header));
    QList<QByteArray> datas;
    for (int i = 0; i < frames.size(); ++i) {
        datas.append(iconFrame(frames.at(i)));
        const int side = frames.at(i).width();
        const GroupEntry entry{BYTE(side >= 256 ? 0 : side), BYTE(side >= 256 ? 0 : side), 0, 0,
                               1, 32, DWORD(datas.last().size()), WORD(i + 1)};
        group.append(reinterpret_cast<const char*>(&entry), sizeof(entry));
    }
    bool ok = true;
    for (int i = 0; i < datas.size(); ++i)
        ok = ok && UpdateResourceW(update, MAKEINTRESOURCEW(3) /* RT_ICON */, MAKEINTRESOURCEW(i + 1),
                                   MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                                   datas[i].data(), DWORD(datas[i].size()));
    ok = ok && UpdateResourceW(update, MAKEINTRESOURCEW(14) /* RT_GROUP_ICON */, MAKEINTRESOURCEW(1),
                               MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                               group.data(), DWORD(group.size()));
    if (!EndUpdateResourceW(update, ok ? FALSE : TRUE) || !ok)
        return {};
    return QDir::fromNativeSeparators(path);
}

// Square artwork: `colour` inside [inset, side - inset), transparent around it.
QImage art(int side, int inset, QRgb colour)
{
    QImage image(side, side, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = inset; y < side - inset; ++y)
        for (int x = inset; x < side - inset; ++x)
            image.setPixel(x, y, colour);
    return image;
}

QRect opaqueBounds(const QImage& source)
{
    const QImage image = source.convertToFormat(QImage::Format_ARGB32);
    QRect bounds;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > 128)
                bounds |= QRect(x, y, 1, 1);
    return bounds;
}

} // namespace

// GameIconCache resolves MSIX/GDK package artwork from a manifest before
// falling back to the shell icon. These tests exercise the manifest-parsing
// and asset-selection helpers directly (real temp files, no Shell API, no
// writes to the real gamehq-data cache) plus the early-exit paths of
// iconPathForExecutable that never touch the filesystem cache at all.
class TestGameIconCache : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Extracted icons go to a throwaway data directory, never the
        // owner's GameHQ library.
        QStandardPaths::setTestModeEnabled(true);
    }

    // #42 through the real shell: executables whose icon resources stop below
    // 256 px. The library icon must fill its frame without cropping artwork.
    void shellIconsFromSmallIconResourcesFillTheFrame_data()
    {
        QTest::addColumn<QList<int>>("sides");
        QTest::addColumn<int>("inset");
        QTest::newRow("32 px only, full bleed") << QList<int>{32} << 0;
        QTest::newRow("16 + 32 + 48 px, full bleed") << QList<int>{16, 32, 48} << 0;
        QTest::newRow("48 px only, small margin") << QList<int>{48} << 3;
        QTest::newRow("48 px only, padded artwork") << QList<int>{48} << 12;
        QTest::newRow("16 px only, full bleed") << QList<int>{16} << 0;
        QTest::newRow("64 px only, full bleed") << QList<int>{64} << 0;
        QTest::newRow("96 px only, full bleed") << QList<int>{96} << 0;
        QTest::newRow("128 px only, full bleed") << QList<int>{128} << 0;
        QTest::newRow("256 px present, padded artwork") << QList<int>{32, 256} << 64;
    }

    void shellIconsFromSmallIconResourcesFillTheFrame()
    {
        QFETCH(QList<int>, sides);
        QFETCH(int, inset);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QList<QImage> frames;
        const int largest = sides.last();
        for (const int side : sides)
            frames.append(art(side, inset * side / largest, qRgba(210, 40, 40, 255)));
        const QString exe = writeExecutableWithIcons(dir, QStringLiteral("SmallIconGame.exe"), frames);
        QVERIFY2(!exe.isEmpty(), "could not write the icon resources");

        const QString iconPath = GameIconCache::iconPathForExecutable(exe);
        QVERIFY(!iconPath.isEmpty());
        const auto removeIcon = qScopeGuard([&] { QFile::remove(iconPath); });
        const QImage icon(iconPath);
        QVERIFY(!icon.isNull());
        QCOMPARE(icon.width(), icon.height());
        QVERIFY2(icon.width() >= 64, qPrintable(QString::number(icon.width())));
        // The artwork keeps its designed share of the frame, centred: no
        // corner glyph in an empty tile, and no padding cut away.
        const QRect bounds = opaqueBounds(icon);
        QVERIFY(!bounds.isEmpty());
        const double expected = double(largest - 2 * inset) / largest;
        const QString detail = QStringLiteral("icon %1 px, artwork %2x%3 at %4,%5 (expected share %6)")
            .arg(icon.width()).arg(bounds.width()).arg(bounds.height())
            .arg(bounds.x()).arg(bounds.y()).arg(expected);
        QVERIFY2(qAbs(double(bounds.width()) / icon.width() - expected) < 0.08, qPrintable(detail));
        QVERIFY2(qAbs(double(bounds.height()) / icon.height() - expected) < 0.08, qPrintable(detail));
        const QPointF centre = QRectF(bounds).center();
        QVERIFY2(qAbs(centre.x() / icon.width() - 0.5) < 0.06
                 && qAbs(centre.y() / icon.height() - 0.5) < 0.06, qPrintable(detail));
    }

    // A library filled by an older extractor keeps its files on disk; the
    // current key must miss them, extract again and then hit its own cache.
    void olderFormatCacheEntriesAreReExtracted()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString exe = writeExecutableWithIcons(dir, QStringLiteral("CachedGame.exe"),
                                                     {art(32, 0, qRgba(30, 160, 60, 255))});
        QVERIFY(!exe.isEmpty());
        QCOMPARE(GameIconCache::formatVersion(), QStringLiteral("v5"));
        const QString current = GameIconCache::iconPathForExecutable(exe);
        QVERIFY(!current.isEmpty());
        QVERIFY2(current.contains(QLatin1String("qttest"), Qt::CaseInsensitive), qPrintable(current));
        QVERIFY(QFile::remove(current));
        // v3: the uncropped jumbo tile; v4: a crop rounded to 96 or 64 px.
        QStringList oldPaths;
        for (const QByteArray& format : {QByteArrayLiteral("v3"), QByteArrayLiteral("v4")})
            oldPaths << QFileInfo(current).absolutePath() + QLatin1Char('/')
                + QString::fromLatin1(QCryptographicHash::hash(format + '\0' + exe.toUtf8(),
                                                               QCryptographicHash::Sha1).toHex())
                + QStringLiteral(".png");
        QImage stale(256, 256, QImage::Format_ARGB32);
        stale.fill(Qt::transparent);
        stale.setPixel(1, 1, qRgba(0, 0, 0, 255));
        for (const QString& oldPath : oldPaths)
            QVERIFY(stale.save(oldPath, "png"));
        const auto cleanup = qScopeGuard([&] {
            for (const QString& oldPath : oldPaths)
                QFile::remove(oldPath);
            QFile::remove(current);
        });

        const QString fresh = GameIconCache::iconPathForExecutable(exe);
        QCOMPARE(fresh, current);
        QVERIFY(!oldPaths.contains(fresh));
        const QImage icon(fresh);
        QVERIFY(opaqueBounds(icon).width() > icon.width() * 9 / 10);
        const QDateTime written = QFileInfo(fresh).lastModified();
        QCOMPARE(GameIconCache::iconPathForExecutable(exe), fresh);
        QCOMPARE(QFileInfo(fresh).lastModified(), written);
        for (const QString& oldPath : oldPaths)
            QVERIFY(QFileInfo::exists(oldPath));   // the extractor never deletes files itself
    }

    void emptyExecutablePathIsRejected()
    {
        QVERIFY(GameIconCache::iconPathForExecutable(QString()).isEmpty());
    }

    void nonexistentExecutablePathIsRejected()
    {
        QVERIFY(GameIconCache::iconPathForExecutable(
                    QStringLiteral("C:/definitely/not/a/real/path.exe")).isEmpty());
    }

    void logoReferencesAreRankedLargestTileFirst()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString manifestPath = dir.filePath(QStringLiteral("AppxManifest.xml"));
        QFile file(manifestPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        // Attributes deliberately listed out of priority order, to prove the
        // function ranks them rather than returning first-seen-first.
        //
        // The xmlns:uap URI is built at runtime from two QStringLiteral tokens
        // ("http:" + "//" + "schemas...") on purpose. The Qt moc lexer treats
        // `//` inside any single string literal (raw or ordinary, even when
        // split across adjacent literals that the C++ compiler would later
        // concatenate) as a comment and then fails to find the Q_OBJECT class,
        // producing an empty .moc file. Building the URI from `+` at runtime
        // keeps the real Microsoft namespace URI in the test while making moc
        // see only one `/` per token.
        const QString nsUri = QStringLiteral("http:") + QStringLiteral("//") +
                              QStringLiteral("schemas.microsoft.com/appx/manifest/uap/windows10");
        file.write(QStringLiteral(
            "<?xml version=\"1.0\"?>"
            "<Package xmlns:uap=\"%1\">"
            "<Applications><Application>"
            "<uap:VisualElements Square44x44Logo=\"Assets\\Square44x44Logo.png\" "
            "Square150x150Logo=\"Assets\\Square150x150Logo.png\" "
            "Square480x480Logo=\"Assets\\Square480x480Logo.png\" />"
            "</Application></Applications>"
            "</Package>").arg(nsUri).toUtf8());
        file.close();

        const QStringList refs = GameIconCache::manifestLogoReferencesForTesting(manifestPath);
        QCOMPARE(refs.size(), 3);
        QCOMPARE(refs.at(0), QStringLiteral("Assets\\Square480x480Logo.png"));
        QCOMPARE(refs.at(1), QStringLiteral("Assets\\Square150x150Logo.png"));
        QCOMPARE(refs.at(2), QStringLiteral("Assets\\Square44x44Logo.png"));
    }

    void malformedManifestYieldsNoReferencesSafely()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString manifestPath = dir.filePath(QStringLiteral("AppxManifest.xml"));
        QFile file(manifestPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        // "uap:" prefix used without a xmlns:uap declaration: not well-formed
        // XML. The parser must fail safely and return no references, not crash.
        file.write(R"(<?xml version="1.0"?>
<Package>
  <Applications>
    <Application>
      <uap:VisualElements Square44x44Logo="Assets\Square44x44Logo.png" />
    </Application>
  </Applications>
</Package>)");
        file.close();

        QVERIFY(GameIconCache::manifestLogoReferencesForTesting(manifestPath).isEmpty());
    }

    void logoElementFormIsAlsoRecognized()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString manifestPath = dir.filePath(QStringLiteral("AppxManifest.xml"));
        QFile file(manifestPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"(<?xml version="1.0"?>
<Package>
  <Properties>
    <Logo>Assets\StoreLogo.png</Logo>
  </Properties>
</Package>)");
        file.close();

        const QStringList refs = GameIconCache::manifestLogoReferencesForTesting(manifestPath);
        QCOMPARE(refs, QStringList{ QStringLiteral("Assets\\StoreLogo.png") });
    }

    void manifestWithNoRecognizedLogoYieldsNoReferences()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString manifestPath = dir.filePath(QStringLiteral("AppxManifest.xml"));
        QFile file(manifestPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"(<?xml version="1.0"?><Package><Identity Name="Foo" /></Package>)");
        file.close();

        QVERIFY(GameIconCache::manifestLogoReferencesForTesting(manifestPath).isEmpty());
    }

    void missingManifestFileYieldsNoReferences()
    {
        QVERIFY(GameIconCache::manifestLogoReferencesForTesting(
                    QStringLiteral("C:/no/such/manifest.xml")).isEmpty());
    }

    void assetResolutionPrefersHighestResolutionQualifiedVariant()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("Assets")));

        auto writeBytes = [&](const QString& relative, int size) {
            QFile f(dir.filePath(relative));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QByteArray(size, 'x'));
        };
        // Three qualified variants of the same logical asset; the largest
        // file (highest resolution) must be the one picked.
        writeBytes(QStringLiteral("Assets/Square150x150Logo.scale-100.png"), 100);
        writeBytes(QStringLiteral("Assets/Square150x150Logo.scale-150.png"), 300);
        writeBytes(QStringLiteral("Assets/Square150x150Logo.scale-200.png"), 500);

        const QString resolved = GameIconCache::resolveManifestAssetForTesting(
            dir.path(), QStringLiteral("Assets\\Square150x150Logo.png"));
        QCOMPARE(resolved, QDir(dir.filePath(QStringLiteral("Assets")))
                                .filePath(QStringLiteral("Square150x150Logo.scale-200.png")));
    }

    void assetResolutionReturnsDirectFileWhenPresent()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("Assets")));
        QFile f(dir.filePath(QStringLiteral("Assets/Logo.png")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("data");
        f.close();

        const QString resolved = GameIconCache::resolveManifestAssetForTesting(
            dir.path(), QStringLiteral("Assets\\Logo.png"));
        QCOMPARE(resolved, dir.filePath(QStringLiteral("Assets/Logo.png")));
    }

    void assetResolutionReturnsEmptyWhenNothingOnDisk()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString resolved = GameIconCache::resolveManifestAssetForTesting(
            dir.path(), QStringLiteral("Assets\\Missing.png"));
        QVERIFY(resolved.isEmpty());
    }

    void paddedJumboTileIsCroppedToTheIconFrame()
    {
        // #42: a 48 px icon painted into the corner of a transparent 256 px tile.
        QImage tile(256, 256, QImage::Format_ARGB32);
        tile.fill(Qt::transparent);
        for (int y = 2; y < 46; ++y)
            for (int x = 3; x < 45; ++x)
                tile.setPixel(x, y, qRgba(200, 40, 40, 255));
        const QImage cropped = GameIconCache::cropShellIconPaddingForTesting(tile);
        QCOMPARE(cropped.size(), QSize(48, 48));
        QCOMPARE(qAlpha(cropped.pixel(3, 2)), 255);
        QCOMPARE(qAlpha(cropped.pixel(0, 0)), 0);

        // At 175 % the shell pastes an 84 px extra-large icon: crop exactly
        // that square, so padded artwork stays centred instead of being cut
        // down to the next standard frame (64 px).
        QImage scaled(256, 256, QImage::Format_ARGB32);
        scaled.fill(Qt::transparent);
        for (int y = 21; y < 63; ++y)
            for (int x = 21; x < 63; ++x)
                scaled.setPixel(x, y, qRgba(200, 40, 40, 255));
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(scaled, 84).size(), QSize(84, 84));
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(scaled).size(), QSize(64, 64));
    }

    void fullSizeAndCentredIconsAreLeftAlone()
    {
        QImage full(256, 256, QImage::Format_ARGB32);
        full.fill(Qt::transparent);
        for (int y = 20; y < 236; ++y)
            for (int x = 20; x < 236; ++x)
                full.setPixel(x, y, qRgba(10, 120, 200, 255));
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(full).size(), QSize(256, 256));

        // Deliberately small artwork centred in the tile is the author's choice.
        QImage centred(256, 256, QImage::Format_ARGB32);
        centred.fill(Qt::transparent);
        for (int y = 100; y < 156; ++y)
            for (int x = 100; x < 156; ++x)
                centred.setPixel(x, y, qRgba(10, 200, 10, 255));
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(centred).size(), QSize(256, 256));

        // A badge inside the top-left quadrant but away from the origin.
        QImage badge(256, 256, QImage::Format_ARGB32);
        badge.fill(Qt::transparent);
        for (int y = 64; y < 128; ++y)
            for (int x = 64; x < 128; ++x)
                badge.setPixel(x, y, qRgba(200, 200, 10, 255));
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(badge).size(), QSize(256, 256));

        QImage empty(256, 256, QImage::Format_ARGB32);
        empty.fill(Qt::transparent);
        QCOMPARE(GameIconCache::cropShellIconPaddingForTesting(empty).size(), QSize(256, 256));
    }

    void formatVersionIsNonEmptyAndStable()
    {
        // Cache-key input for CaptureDatabase's re-extraction sentinel; it must
        // never be empty, and calling it twice must be stable within a run.
        const QString version = GameIconCache::formatVersion();
        QVERIFY(!version.isEmpty());
        QCOMPARE(version, GameIconCache::formatVersion());
    }
};

// QApplication: the shell icon fallback goes through QFileIconProvider.
// No window is ever created.
QTEST_MAIN(TestGameIconCache)
#include "tst_gameiconcache.moc"
