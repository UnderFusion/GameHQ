// One cursor for mouse, keyboard and controller in the gallery window. Loads the
// shipped Main.qml (real sidebar, grid, pad router, Settings and viewer) with
// stubbed services and drives it with window events and controller signals.
#include "capture/ReplayBufferState.h"
#include "ui/NavigationCursor.h"
#include "ui/WindowChrome.h"

#include <QAccessible>
#include <QDir>
#include <QFile>
#include <QJSValue>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <qpa/qwindowsysteminterface.h>

#include <memory>
#include <vector>

class InputStub : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* bindingEditor READ bindingEditor CONSTANT)
public:
    Q_INVOKABLE bool handleKeyPressed(int key, int, bool)
    {
        switch (key) {
        case Qt::Key_Up: emit desktopNavigateVertical(-1); return true;
        case Qt::Key_Down: emit desktopNavigateVertical(1); return true;
        case Qt::Key_Left: emit desktopNavigate(-1); return true;
        case Qt::Key_Right: emit desktopNavigate(1); return true;
        default: return false;
        }
    }
    Q_INVOKABLE bool handleKeyReleased(int, int) { return false; }
    Q_INVOKABLE void play(const QString&) {}
    Q_INVOKABLE void setDesktopFocused(bool) {}
    Q_INVOKABLE void setPlaybackActive(bool) {}
    Q_INVOKABLE void cancelNavigationRepeat() {}
    Q_INVOKABLE QVariantMap keyboardShortcuts() const { return shortcuts; }
    QObject* bindingEditor() { return this; }
    QVariantMap shortcuts;
signals:
    void desktopConfirm();
    void desktopNavigate(int direction);
    void desktopNavigateVertical(int direction);
    void desktopBack();
    void desktopFavorite();
    void desktopMenu();
    void desktopTabStep(int direction);
    void desktopSettings();
    void desktopZoom(int direction);
    void desktopBulkToggle();
    void desktopScroll(int direction);
    void playbackPlayPause();
    void playbackSeek(int direction);
    void frameGrabRequested();
};

class GalleryCursorTest : public QObject
{
    Q_OBJECT
    QTemporaryDir m_module;
    InputStub m_input;
    std::vector<std::unique_ptr<QObject>> m_stubs;
    QObject* m_app = nullptr;
    QObject* m_updates = nullptr;
    QObject* m_languages = nullptr;
    QObject* m_pump = nullptr;
    QQmlEngine m_engine;
    std::unique_ptr<QQuickWindow> m_window;
    QQuickWindow* m_viewer = nullptr;

    std::unique_ptr<QObject> create(const QByteArray& qml)
    {
        QQmlComponent component(&m_engine);
        component.setData(qml, QUrl::fromLocalFile(
            QStringLiteral(GAMEHQ_SOURCE_DIR "/src/ui/qml/gallery-cursor-stubs.qml")));
        std::unique_ptr<QObject> object(component.create());
        if (!object)
            qWarning().noquote() << component.errorString();
        return object;
    }

    static void collect(QQuickItem* item, const char* property, QList<QQuickItem*>& found)
    {
        if (item->metaObject()->indexOfProperty(property) >= 0)
            found.append(item);
        for (auto* child : item->childItems())
            collect(child, property, found);
    }
    QList<QQuickItem*> items(const char* property) const
    {
        QList<QQuickItem*> found;
        collect(m_window->contentItem(), property, found);
        return found;
    }
    QQuickItem* row(const QString& label) const
    {
        for (auto* item : items("sidebarHovered"))
            if (item->property("label").toString() == label)
                return item;
        return nullptr;
    }
    QQuickItem* tile(const QString& date) const
    {
        for (auto* item : items("ringVisible"))
            if (item->property("dateText").toString() == date)
                return item;
        return nullptr;
    }
    // Everything that currently draws a cursor ring, by name.
    QStringList rings() const
    {
        QStringList names;
        for (auto* item : items("sidebarHovered"))
            if (item->property("sidebarHovered").toBool() || item->property("showsFocus").toBool())
                names.append(item->property("label").toString());
        for (auto* item : items("ringVisible"))
            if (item->property("ringVisible").toBool())
                names.append(item->property("dateText").toString());
        return names;
    }
    QStringList selectedTiles() const
    {
        QStringList names;
        for (auto* item : items("ringVisible"))
            if (item->property("selected").toBool())
                names.append(item->property("dateText").toString());
        return names;
    }
    // Near the leading edge: without translations the raw text ids stretch the
    // sidebar rows far past the sidebar's clipped width.
    static QPoint hitPoint(QQuickItem* item)
    {
        return item->mapToScene(QPointF(qMin(item->width() / 2, 80.0), item->height() / 3)).toPoint();
    }
    void click(QQuickItem* item)
    {
        QVERIFY(item);
        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, hitPoint(item));
        QCoreApplication::processEvents();
    }

    // A single click on a tile opens the viewer; return to the gallery the way
    // closing it does.
    void clickTile(const QString& date, int index)
    {
        click(tile(date));
        QVERIFY(m_viewer->isVisible());
        QCOMPARE(m_viewer->property("index").toInt(), index);
        QVERIFY(QMetaObject::invokeMethod(m_viewer, "close"));
        QVERIFY(!m_viewer->isVisible());
        m_window->requestActivate();
        QTRY_VERIFY(m_window->isActive());
        QTRY_VERIFY(!m_window->property("controllerFocusRestorePending").toBool());
    }
    // Rows are labelled by their translation id in this untranslated harness.
    static QString category(const char* key)
    {
        return QStringLiteral("gamehq.navigation.category.") + QLatin1String(key);
    }
    void setGameRunning(bool running)
    {
        m_app->setProperty("currentGameId", running ? 8 : -1);
        m_app->setProperty("currentGameAvailable", running);
        QCoreApplication::processEvents();
    }
    QList<QQuickItem*> focusRings() const
    {
        QList<QQuickItem*> found;
        for (auto* item : items("showsFocus"))
            if (item->property("showsFocus").toBool())
                found.append(item);
        return found;
    }
    // The object behind a Main.qml dialog, by a function and a property only it has.
    QQuickItem* dialog(const char* title) const
    {
        for (auto* item : items("landingItem"))
            if (item->property("title").toString() == QLatin1String(title))
                return item;
        return nullptr;
    }
    QQuickItem* about() const
    {
        const auto found = items("postUpdateGreeting");
        return found.isEmpty() ? nullptr : found.first();
    }
    static bool isInside(const QQuickItem* item, const QQuickItem* ancestor)
    {
        for (; item; item = item->parentItem())
            if (item == ancestor)
                return true;
        return false;
    }
    bool focusInside(const QQuickItem* ancestor) const
    {
        return isInside(m_window->activeFocusItem(), ancestor);
    }
    // Tab forwards past every control and back again never leaves the dialog.
    void verifyTabStaysInside(QQuickItem* scope)
    {
        QTRY_VERIFY(focusInside(scope));
        QSet<QQuickItem*> visited;
        for (int step = 0; step < 12; ++step) {
            QTest::keyClick(m_window.get(), Qt::Key_Tab);
            QVERIFY2(focusInside(scope), qPrintable(QStringLiteral("Tab %1").arg(step)));
            visited.insert(m_window->activeFocusItem());
        }
        QVERIFY(visited.size() > 1);
        QVERIFY(m_window->property("navCursorVisible").toBool());
        for (int step = 0; step < 12; ++step) {
            auto* before = m_window->activeFocusItem();
            QTest::keyClick(m_window.get(), Qt::Key_Tab, Qt::ShiftModifier);
            QVERIFY2(focusInside(scope), qPrintable(QStringLiteral("Shift+Tab %1").arg(step)));
            QVERIFY(m_window->activeFocusItem() != before);
        }
    }
    void openSettings(int index)
    {
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openSettings"));
        QTRY_VERIFY(m_window->activeFocusItem()
                    && m_window->activeFocusItem()->property("selected").toBool());
        for (auto* item : items("categoryKeys"))
            QVERIFY(QMetaObject::invokeMethod(item, "selectCategory", Q_ARG(QVariant, index),
                                              Q_ARG(QVariant, true)));
        QCoreApplication::processEvents();
        // A page keeps its scroll position; every case starts at the top.
        for (auto* view : items("contentY"))
            if (view->isVisible())
                view->setProperty("contentY", 0);
    }
    // Scrolls the page until a control of this type lies under `area`, and
    // returns it with a point inside both.
    std::pair<QQuickItem*, QPoint> settingUnder(const QByteArray& type, const QRectF& area) const
    {
        for (int step = 0; step < 150; ++step) {
            for (auto* item : items("showsFocus")) {
                const QRectF shared = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()))
                                          .intersected(area);
                if (item->isVisible() && item->isEnabled() && shared.width() > 16 && shared.height() > 16
                    && QByteArray(item->metaObject()->className()).startsWith(type + "_"))
                    return {item, shared.center().toPoint()};
            }
            for (auto* view : items("contentY")) {
                const qreal room = view->property("contentHeight").toReal() - view->height();
                if (view->isVisible() && room > 0 && !isInside(view, about()))
                    view->setProperty("contentY", qMin(room, view->property("contentY").toReal() + 8));
            }
            QTest::qWait(1);
        }
        return {nullptr, {}};
    }
    // The first Settings control of this component type, scrolled fully into view.
    QQuickItem* settingsControl(const QByteArray& type) const
    {
        const QRectF viewport(0, 60, m_window->width(), m_window->height() - 120);
        for (int step = 0; step < 20; ++step) {
            for (auto* item : items("showsFocus")) {
                if (QByteArray(item->metaObject()->className()).startsWith(type + "_")
                    && item->isVisible()
                    && item->isEnabled()
                    && viewport.contains(item->mapRectToScene(
                        QRectF(0, 0, item->width(), item->height()))))
                    return item;
            }
            for (auto* settings : items("categoryKeys"))
                QMetaObject::invokeMethod(settings, "padScroll", Q_ARG(QVariant, 1));
            QTest::qWait(20);
        }
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        qmlRegisterType<NavigationCursor>("GameHQ", 1, 0, "NavigationCursor");
        qmlRegisterType<WindowChrome>("GameHQ", 1, 0, "WindowChrome");
        qmlRegisterUncreatableType<ReplayBufferState>("GameHQ", 1, 0, "ReplayBufferState",
                                                      QStringLiteral("state only"));
        // The app finds Theme, Brand and the Settings pages in its compiled
        // module; index the same shipped files here.
        const QString qml = QStringLiteral(GAMEHQ_SOURCE_DIR "/src/ui/qml/");
        QByteArray index = "module GameHQ\n";
        for (const auto* name : {"Theme", "Brand"})
            index += QByteArray("singleton ") + name + " 1.0 "
                     + QUrl::fromLocalFile(qml + QLatin1String(name) + ".qml").toEncoded() + '\n';
        auto pages = QDir(qml + "settings").entryInfoList({QStringLiteral("*.qml")});
        pages.append(QFileInfo(qml + "HelpView.qml"));
        for (const auto& page : pages)
            index += page.baseName().toUtf8() + " 1.0 "
                     + QUrl::fromLocalFile(page.filePath()).toEncoded() + '\n';
        QVERIFY(m_module.isValid() && QDir(m_module.path()).mkdir(QStringLiteral("GameHQ")));
        QFile qmldir(m_module.filePath(QStringLiteral("GameHQ/qmldir")));
        QVERIFY(qmldir.open(QIODevice::WriteOnly) && qmldir.write(index) == index.size());
        qmldir.close();
        m_engine.addImportPath(m_module.path());
        auto* context = m_engine.rootContext();
        const auto stub = [this, context](const char* name, const QByteArray& body) {
            m_stubs.push_back(create("import QtQuick\nimport QtQml.Models\nQtObject { id: stub\n" + body + "}"));
            context->setContextProperty(QString::fromLatin1(name), m_stubs.back().get());
            return m_stubs.back().get();
        };
        m_app = stub("app", R"qml(
    property var games: [{ id: 7, name: "Alpha" }, { id: 8, name: "Beta" }]
    property string category: "recent"
    property int gameId: -1
    property bool currentGameAvailable: false
    property int currentGameId: -1
    property string version: "0"
    property bool startMinimized: false
    property var watchedFolders: []
    property var managedRoots: []
    property string hdrStatusText: hdrState
    property string hdrState: "inactive"
    property bool hdrDisplayActive: hdrState === "active"
    property var unavailableCaptureRoots: []
    property int healthChecks: 0
    function refreshCaptureRootHealth() { stub.healthChecks += 1 }
    signal captureLocationsChanged()
    property string logsRoot: ""
    property string selectedLogsRoot: ""
    property int opened: 0
    property ListModel gallery: ListModel {
        function rowOf(path) { return -1 }
        function deletionTargets(rows) { return rows.map(row => ({ filePath: "p" + row })) }
        function confirmedRows(paths) {
            for (let row = 0; row < count; ++row)
                if (get(row).filePath === paths[0].filePath)
                    return [row]
            return []
        }
    }
    property QtObject windowPlacement: QtObject {
        function restoredWindowGeometry() { return Qt.rect(0, 0, 1280, 900) }
        property int checks: 0
        function settleWindowPlacement(window) { checks += 1; return 0 }
        function windowPlacementSettled(window) { return false }
    }
    property QtObject navigation: QtObject {
        function page() { return "gallery" }
        function rememberPage(page) {}
        function persistView(page, category, gameId) {}
        function settingsCategory() { return "general" }
        function rememberSettingsCategory(key) {}
    }
    signal configChanged(string key, var value)
    signal configGroupReset(string prefix)
    property var written: []
    property string windowStyle: "compact"
    function config(key, fallback) { return key === "theme.window_style" ? stub.windowStyle : fallback }
    function setConfig(key, value) { stub.written = stub.written.concat([key]) }
    function setConfigValues(values) {}
    function resetAllConfig() { return true }
    function deleteCapture(row) { gallery.remove(row) }
    function restoreCapture(row) { gallery.insert(row, stub.capture(row)) }
    function capture(i) {
        return { thumbnail: "", captureType: "screenshot", gameName: "G",
                 dateText: "t" + i, favorite: false, filePath: "p" + i }
    }
    function givePicture(row, path) { gallery.setProperty(row, "thumbnail", path) }
    function setGameCategory(key, id) { stub.category = key; stub.gameId = id }
    function setGame(id) { stub.gameId = id }
    function swapGames() { stub.games = [stub.games[1], stub.games[0]] }
    function setGamePinned(id, pinned) { stub.swapGames() }
    function requestDesktopFocus() {}
    function openLogsFolder() { stub.opened += 1 }
    function openDataFolder() { stub.opened += 1 }
    function copyDiagnosticSummary() { stub.opened += 1 }
    Component.onCompleted: {
        for (let i = 0; i < 24; ++i)
            gallery.append(stub.capture(i))
    }
)qml");
        QVERIFY(m_app);
        m_languages = stub("languageManager", R"qml(
    property int layoutDirection: Qt.LeftToRight
    property int translationRevision: 0
    property string requestedLanguage: "system"
    property var availableLanguages: [{ nativeName: "Polski", tag: "pl" }]
    function formatInteger(value) { return String(value) }
    function formatDecimal(value) { return String(value) }
    function formatDate(value) { return "" }
    function formatDateTime(value) { return "" }
)qml");
        QVERIFY(m_languages);
        m_updates = stub("updates", R"qml(
    property string stateName: "idle"
    property string latestVersion: ""
    property string installedVersion: "0"
    property string errorText: ""
    property bool failedDuringCheck: false
    property bool waitingForStable: false
    property real progress: 0
    property var lastChecked: null
    property var publishedAt: null
    property var size: 0
    property int installs: 0
    function downloadAndInstall() { stub.installs += 1 }
)qml");
        QVERIFY(m_updates);
        QVERIFY(stub("shareService", "property bool busy: false\nproperty var providers: []\n"
                                     "property var targets: []\nproperty string lastError: ''\n"
                                     "property bool sharingEnabled: true\nfunction close() {}\n"));
        QVERIFY(stub("notifications", "function post(a, b, c, d) {}\n"));
        QVERIFY(stub("steamInput", "property var pendingControls: []\nproperty var boundControls: []\n"
                                   "property string gameName: ''\nproperty bool enabled: false\n"));
        m_pump = stub("framePump", "property string profileKey: ''\nproperty int bufferState: 0\n"
                                   "property bool capturePaused: false\n"
                                   "function resourceSnapshot() { return ({}) }\n"
                                   "function metrics() { return ({}) }\n");
        QVERIFY(m_pump);
        QVERIFY(stub("telegramAccount", "property string state: ''\nproperty string errorCode: ''\n"
                                        "property bool hasCredentials: false\n"));
        context->setContextProperty(QStringLiteral("input"), &m_input);
        context->setContextProperty(QStringLiteral("sounds"), &m_input);

        QQmlComponent component(&m_engine, QUrl::fromLocalFile(
            QStringLiteral(GAMEHQ_SOURCE_DIR "/src/ui/qml/Main.qml")));
        m_window.reset(qobject_cast<QQuickWindow*>(component.create()));
        QVERIFY2(m_window, qPrintable(component.errorString()));
        for (auto* child : m_window->findChildren<QQuickWindow*>())
            if (child->metaObject()->indexOfProperty("galleryModel") >= 0)
                m_viewer = child;
        QVERIFY(m_viewer);
        m_window->requestActivate();
        QTRY_VERIFY(m_window->isActive());
        QTRY_VERIFY(tile(QStringLiteral("t4")));
        QTRY_VERIFY(row(QStringLiteral("Beta")));
    }

    // Every case starts from a plain click on the first tile.
    void init()
    {
        setGameRunning(false);
        QVERIFY(QMetaObject::invokeMethod(about(), "close"));
        m_window->setProperty("settingsOpen", false);
        QTRY_VERIFY(tile(QStringLiteral("t0")) && tile(QStringLiteral("t0"))->isVisible());
        clickTile(QStringLiteral("t0"), 0);
        QCOMPARE(rings(), QStringList());
    }

    void clickSelectsWithoutRingAndNavigationContinuesThere()
    {
        clickTile(QStringLiteral("t1"), 1);
        QCOMPARE(selectedTiles(), QStringList{QStringLiteral("t1")});
        QCOMPARE(rings(), QStringList());
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(rings(), QStringList{QStringLiteral("t2")});
        clickTile(QStringLiteral("t1"), 1);
        QCOMPARE(rings(), QStringList());
        emit m_input.desktopNavigate(-1);
        QCOMPARE(rings(), QStringList{QStringLiteral("t0")});
    }

    void hoverDoesNotMoveTheCursor()
    {
        const QPoint other = hitPoint(tile(QStringLiteral("t2")));
        QTest::mouseMove(m_window.get(), other);
        QTest::mouseMove(m_window.get(), other + QPoint(5, 5));
        QCoreApplication::processEvents();
        QCOMPARE(selectedTiles(), QStringList{QStringLiteral("t0")});
        emit m_input.desktopNavigate(1);
        QCOMPARE(rings(), QStringList{QStringLiteral("t1")});
    }

    void sidebarClickOwnsTheCursor()
    {
        click(row(category("favorites")));
        QCOMPARE(m_app->property("category").toString(), QStringLiteral("favorites"));
        QCOMPARE(rings(), QStringList());
        QCOMPARE(selectedTiles(), QStringList());
        emit m_input.desktopNavigateVertical(1);
        QCOMPARE(rings(), QStringList{category("screenshots")});
        // The keyboard continues from the same place, and back into the grid.
        QTest::keyClick(m_window.get(), Qt::Key_Down);
        QCOMPARE(rings(), QStringList{category("clips")});
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(rings(), QStringList{QStringLiteral("t0")});
    }

    // The reported screenshot: the ring slid from Recent to Game favorites
    // when a game started and two rows appeared above it.
    void startingAGameKeepsTheCursorRow()
    {
        click(row(category("recent")));
        emit m_input.desktopNavigateVertical(-1);
        emit m_input.desktopNavigateVertical(1);
        QCOMPARE(rings(), QStringList{category("recent")});
        setGameRunning(true);
        QVERIFY(row(category("game_favorites")));
        QCOMPARE(rings(), QStringList{category("recent")});
        setGameRunning(false);
        QCOMPARE(rings(), QStringList{category("recent")});
    }

    void reorderingGamesKeepsTheCursorRow()
    {
        click(row(QStringLiteral("Beta")));
        const int before = m_window->property("sidebarHoverIndex").toInt();
        QVERIFY(QMetaObject::invokeMethod(m_app, "swapGames"));
        QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), before - 1);
        QVERIFY(QMetaObject::invokeMethod(m_app, "swapGames"));
        QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), before);
    }

    // Every window style of Settings > General: the window buttons are there
    // exactly when Windows draws none, and nothing of the title row is under them.
    void windowStylesPlaceTheirButtons_data()
    {
        QTest::addColumn<QString>("style");
        QTest::addColumn<bool>("ownButtons");
        QTest::addColumn<bool>("header");
        QTest::newRow("no header") << "compact" << true << false;
        QTest::newRow("blended") << "seamless" << true << true;
        QTest::newRow("bar") << "raised" << true << true;
        QTest::newRow("Windows") << "classic" << false << false;
        QTest::newRow("unknown value") << "?" << true << false;
    }
    void windowStylesPlaceTheirButtons()
    {
        QFETCH(QString, style);
        QFETCH(bool, ownButtons);
        QFETCH(bool, header);
        const auto apply = [this](const QString& value) {
            QMetaObject::invokeMethod(m_app, "configChanged",
                                      Q_ARG(QString, QStringLiteral("theme.window_style")),
                                      Q_ARG(QVariant, value));
        };
        QCOMPARE(m_window->property("windowStyle").toString(), QStringLiteral("compact"));
        m_app->setProperty("windowStyle", style);
        apply(style);
        const auto restore = qScopeGuard([&] {
            m_app->setProperty("windowStyle", QStringLiteral("compact"));
            apply(QStringLiteral("compact"));
        });
        QCoreApplication::processEvents();
        auto* chrome = m_window->findChild<WindowChrome*>();
        QVERIFY(chrome);
        QCOMPARE(chrome->isCustom(), ownButtons);
        const auto controls = items("maximizeButton");
        QCOMPARE(controls.size(), 1);
        QCOMPARE(controls.first()->isVisible(), ownButtons);
        const auto scene = [](QQuickItem* item) {
            return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
        };
        const QRectF buttons = scene(controls.first());
        if (ownButtons)
            QVERIFY(QRectF(QPointF(0, 0), QSizeF(m_window->size())).contains(buttons));
        for (const bool settings : { false, true }) {
            m_window->setProperty("settingsOpen", settings);
            QCoreApplication::processEvents();
            QCOMPARE(row(category("all"))->isVisible(), true);
            if (!ownButtons)
                continue;   // Windows moves the window by its own title bar
            const auto areas = chrome->property("dragAreas").toList();
            QVERIFY(!areas.isEmpty());
            for (const auto& area : areas) {
                auto* item = area.value<QQuickItem*>();
                QVERIFY(item);
                // The top edge runs above the buttons, the rest beside them.
                if (item->isVisible())
                    QTRY_VERIFY2(!scene(item).intersects(scene(controls.first())),
                                 qPrintable(QDebug::toString(scene(item))));
            }
        }
        const auto headers = items("controlsWidth");
        QCOMPARE(headers.size(), 1);
        QCOMPARE(headers.first()->isVisible(), header);
        // The first tile starts below whatever row holds the buttons.
        m_window->setProperty("settingsOpen", false);
        if (ownButtons)
            QTRY_VERIFY(scene(tile(QStringLiteral("t0"))).top() >= buttons.bottom());
    }

    // A click beside an open list closes it; it must not grab the window.
    void openListTakesTheClickBesideIt()
    {
        auto* chrome = m_window->findChild<WindowChrome*>();
        QVERIFY(chrome);
        const auto areas = [chrome] { return chrome->property("dragAreas").toList().size(); };
        QTRY_VERIFY(areas() > 0);
        QObject* popup = nullptr;
        for (auto* combo : items("popupMinimumWidth"))
            if (combo->isVisible())
                popup = combo->property("popup").value<QObject*>();
        QVERIFY(popup);
        QVERIFY(QMetaObject::invokeMethod(popup, "open"));
        QTRY_VERIFY(popup->property("opened").toBool());
        QCOMPARE(areas(), 0);
        click(items("titleItem").first()->property("titleItem").value<QQuickItem*>());
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_VERIFY(areas() > 0);
        clickTile(QStringLiteral("t1"), 1);   // the gallery takes clicks again
    }

    void windowButtonsReachTheWindow()
    {
        QSignalSpy closing(m_window.get(), &QQuickWindow::visibilityChanged);
        auto* maximize = items("maximizeButton").first()->property("maximizeButton").value<QQuickItem*>();
        QVERIFY(maximize);
        click(maximize);
        QTRY_COMPARE(m_window->visibility(), QWindow::Maximized);
        QTRY_VERIFY(items("maximizeButton").first()->property("maximized").toBool());
        click(maximize);
        QTRY_COMPARE(m_window->visibility(), QWindow::Windowed);
    }

    void windowComesBackAsItWasLeft()
    {
        const auto picture = [this](int row) {
            QMetaObject::invokeMethod(m_app, "givePicture", Q_ARG(QVariant, row),
                                      Q_ARG(QVariant, m_module.filePath(QStringLiteral("shot.png"))));
        };
        const auto pictures = [this] {
            int ready = 0;
            for (auto* image : items("retainWhileLoading"))
                ready += image->property("source").toUrl().fileName() == QLatin1String("shot.png")
                      && image->property("status").toInt() == 1;   // Image.Ready
            return ready;
        };
        QImage shot(64, 36, QImage::Format_RGB32);
        shot.fill(Qt::red);
        QVERIFY(shot.save(m_module.filePath(QStringLiteral("shot.png"))));
        picture(0);
        QTRY_COMPARE(pictures(), 1);
        QTRY_VERIFY(!m_window->property("returning").toBool());

        m_window->showMaximized();
        QTRY_COMPARE(m_window->visibility(), QWindow::Maximized);
        m_window->hide();
        QCOMPARE(pictures(), 1);
        // One that arrives meanwhile is there without waiting for a loader.
        QVERIFY(m_window->property("returning").toBool());
        picture(1);
        QCOMPARE(pictures(), 2);

        WindowChrome::showAsLeft(m_window.get());
        QCOMPARE(m_window->visibility(), QWindow::Maximized);
        QCOMPARE(pictures(), 2);
        QTRY_VERIFY(!m_window->property("returning").toBool());
        m_window->showNormal();
        QTRY_COMPARE(m_window->visibility(), QWindow::Windowed);
    }

    // A control that takes focus on click, and one that only reacts to it.
    // Categories, games, tools: every row once, top to bottom, then around.
    void controllerWalksTheWholeSidebarInOrder()
    {
        setGameRunning(true);
        // New rows are placed by the next layout pass; clicking before it hits another row.
        const auto top = [this](const char* key) { return row(category(key))->mapToScene({}).y(); };
        QTRY_VERIFY(top("game") < top("game_favorites") && top("game_favorites") < top("all"));
        click(row(category("game")));
        QStringList walked;
        qreal previous = -1;
        const int rows = 7 + 2 + 7;
        for (int step = 0; step < rows; ++step) {
            QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), step);
            const QStringList ring = rings();
            QVERIFY(ring.size() <= 1);
            if (!ring.isEmpty() && step > 0) {
                walked.append(ring.first());
                const qreal y = row(ring.first())->mapToScene({}).y();
                QVERIFY2(y > previous, qPrintable(ring.first()));
                previous = y;
            }
            emit m_input.desktopNavigateVertical(1);
        }
        QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), 0);
        QCOMPARE(rings(), QStringList{category("game")});
        emit m_input.desktopNavigateVertical(-1);
        QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), rows - 1);
        QCOMPARE(walked.first(8),
                 QStringList({category("game_favorites"), category("all"), category("recent"),
                              category("favorites"), category("screenshots"), category("clips"),
                              QStringLiteral("Alpha"), QStringLiteral("Beta")}));
        QCOMPARE(walked.size(), 12);   // and Settings, Help, About, Support
    }

    void settingsClickOwnsTheCursor_data()
    {
        QTest::addColumn<int>("page");
        QTest::addColumn<QByteArray>("type");
        QTest::newRow("toggle") << 0 << QByteArray("SettingsToggle");
        QTest::newRow("action tile") << 7 << QByteArray("SettingsActionTile");
    }
    void settingsClickOwnsTheCursor()
    {
        QFETCH(int, page);
        QFETCH(QByteArray, type);
        openSettings(page);
        auto* control = settingsControl(type);
        QVERIFY(control);
        QVERIFY(!control->hasActiveFocus());
        click(control);
        QCOMPARE(m_window->activeFocusItem(), control);
        QCOMPARE(focusRings(), QList<QQuickItem*>());
        // Up moves on inside the options instead of switching category.
        emit m_input.desktopNavigateVertical(-1);
        QCOMPARE(focusRings().size(), 1);
        auto* next = focusRings().first();
        QVERIFY(next != control);
        QVERIFY(!next->property("glyph").isValid());   // not a category button
        QVERIFY(next->mapToScene(QPointF()).y() < control->mapToScene(QPointF()).y());
    }

    void sidebarAndSettingsNeverShowTwoRings()
    {
        openSettings(0);
        emit m_input.desktopNavigateVertical(1);
        QCOMPARE(focusRings().size(), 1);
        emit m_input.desktopNavigate(-1);
        QVERIFY(m_window->property("sidebarFocused").toBool());
        QCOMPARE(focusRings().size(), 0);
        QCOMPARE(rings().size(), 1);
        // Keys reach the sidebar cursor although Settings hides the grid.
        const int before = m_window->property("sidebarHoverIndex").toInt();
        QTest::keyClick(m_window.get(), Qt::Key_Up);
        QCOMPARE(m_window->property("sidebarHoverIndex").toInt(), before - 1);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QVERIFY(!m_window->property("sidebarFocused").toBool());
        QCOMPARE(focusRings().size(), 1);
    }

    void modifiersDoNotShowTheRingAndDragsAreNotClicks()
    {
        QTest::keyClick(m_window.get(), Qt::Key_Shift);
        QCOMPARE(rings(), QStringList());
        auto* cursor = m_window->findChild<NavigationCursor*>();
        QVERIFY(cursor);
        int clicks = 0;
        const auto connection = connect(cursor, &NavigationCursor::clicked, this, [&] { ++clicks; });
        const QPoint from = hitPoint(row(category("recent")));
        QTest::mouseClick(m_window.get(), Qt::RightButton, {}, from);
        QTest::mouseClick(m_window.get(), Qt::MiddleButton, {}, from);
        QCOMPARE(clicks, 0);
        QTest::mousePress(m_window.get(), Qt::LeftButton, {}, from);
        QTest::mouseMove(m_window.get(), from + QPoint(0, 300));
        QTest::mouseRelease(m_window.get(), Qt::LeftButton, {}, from + QPoint(0, 300));
        QCOMPARE(clicks, 0);
        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, from);
        QCOMPARE(clicks, 1);
        disconnect(connection);
    }

    // About covers Settings: a click in it belongs to it alone.
    void clicksInAboutDoNotReachSettings()
    {
        openSettings(7);
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openAbout", Q_ARG(QVariant, false)));
        QTRY_VERIFY(about() && focusInside(about()));
        // The card's own margin: nothing there takes the click.
        const QRectF margin((m_window->width() + 680) / 2 - 22, 100, 20, 700);
        const auto [covered, point] = settingUnder("SettingsActionTile", margin);
        QVERIFY(covered);
        const int opened = m_app->property("opened").toInt();
        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, point);
        QTest::qWait(0);
        QVERIFY(about()->isVisible() && focusInside(about()));
        QVERIFY(!covered->hasActiveFocus());
        QCOMPARE(m_app->property("opened").toInt(), opened);
        // On the scrim the click closes About and does nothing else.
        const auto [beside, scrim] = settingUnder(
            "SettingsActionTile", QRectF((m_window->width() + 680) / 2 + 20, 100, 100, 700));
        QVERIFY(beside);
        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, scrim);
        QTest::qWait(0);
        QVERIFY(!about()->isVisible());
        QVERIFY(!beside->hasActiveFocus());
        QCOMPARE(m_app->property("opened").toInt(), opened);
    }

    // The click that opens a dialog has already asked for the focus move.
    void queuedSettingsClickYieldsToADialog()
    {
        openSettings(0);
        auto* control = settingsControl("SettingsToggle");
        QVERIFY(control);
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openAbout", Q_ARG(QVariant, false)));
        QTRY_VERIFY(focusInside(about()));
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "focusClickedSetting",
                                          Q_ARG(QVariant, QVariant::fromValue(control))));
        QVERIFY(!control->hasActiveFocus());
        QVERIFY(focusInside(about()));
        QVERIFY(QMetaObject::invokeMethod(about(), "close"));
        QCoreApplication::processEvents();
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "focusClickedSetting",
                                          Q_ARG(QVariant, QVariant::fromValue(control))));
        QVERIFY(control->hasActiveFocus());
    }

    // The banner floats over the page; neither its text nor its buttons may
    // touch the setting below.
    void clicksOnTheBannerDoNotReachSettings()
    {
        openSettings(2);
        QQuickItem* banner = nullptr;
        for (auto* item : items("noticeKey"))
            banner = item;
        QVERIFY(banner);
        m_updates->setProperty("latestVersion", QStringLiteral("9.9.9"));
        m_updates->setProperty("stateName", QStringLiteral("UpdateAvailable"));
        const auto restore = qScopeGuard([this] {
            m_updates->setProperty("stateName", QStringLiteral("idle"));
            m_updates->setProperty("latestVersion", QString());
        });
        QTRY_VERIFY(banner->isVisible() && banner->height() > 40);
        QTest::qWait(300);   // height animation

        const auto [covered, point] = settingUnder(
            "SettingsToggle", banner->mapRectToScene(QRectF(0, 0, banner->width(), banner->height())));
        QVERIFY(covered);
        m_app->setProperty("written", QVariantList());
        auto* focused = m_window->activeFocusItem();
        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, point);
        QTest::qWait(0);
        QVERIFY(!covered->hasActiveFocus());
        QCOMPARE(m_window->activeFocusItem(), focused);
        QCOMPARE(m_app->property("written").toList(), QVariantList());
        click(banner->findChild<QQuickItem*>(QStringLiteral("bannerInstallAction")));
        QCOMPARE(m_updates->property("installs").toInt(), 1);
        QVERIFY(!covered->hasActiveFocus());
        QCOMPARE(m_app->property("written").toList(), QVariantList());
    }

    void languageListOpensFromKeyboardAndMouse()
    {
        auto* combo = m_window->findChild<QQuickItem*>(QStringLiteral("sidebarLanguageSelector"));
        QVERIFY(combo);
        auto* popup = combo->property("popup").value<QObject*>();
        QVERIFY(popup);
        const auto open = [popup] { return popup->property("visible").toBool(); };
        for (const int key : {int(Qt::Key_Space), int(Qt::Key_Return), int(Qt::Key_Enter)}) {
            combo->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(m_window.get(), Qt::Key(key));
            QTRY_VERIFY2(open(), qPrintable(QStringLiteral("key %1").arg(key, 0, 16)));
            QTest::keyClick(m_window.get(), Qt::Key_Escape);
            QTRY_VERIFY(!open());
        }
        // Enter in the open list picks the row it is on.
        m_app->setProperty("written", QVariantList());
        combo->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QTRY_VERIFY(open());
        QTest::keyClick(m_window.get(), Qt::Key_Down);
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QTRY_VERIFY(!open());
        QCOMPARE(m_languages->property("requestedLanguage").toString(), QStringLiteral("pl"));
        m_languages->setProperty("requestedLanguage", QStringLiteral("system"));

        QTest::mouseClick(m_window.get(), Qt::LeftButton, {}, hitPoint(combo));
        QTRY_VERIFY(open());
        QVERIFY(QMetaObject::invokeMethod(popup, "close"));
        QTRY_VERIFY(!open());
    }

    void deleteDialogKeepsTabAndReturnsFocus()
    {
        const auto ask = [this](int row) {
            return QMetaObject::invokeMethod(m_window.get(), "askDelete", Q_ARG(QVariant, row),
                                             Q_ARG(QVariant, QStringLiteral("G")),
                                             Q_ARG(QVariant, QStringLiteral("t0")));
        };
        auto* focused = m_window->activeFocusItem();   // the tile, in the grid's content
        QVERIFY(focused);
        auto* grid = focused->parentItem()->parentItem();
        QVERIFY(ask(0));
        auto* confirm = dialog("gamehq.gallery.delete_capture.title");
        QVERIFY(confirm && confirm->isVisible());
        verifyTabStaysInside(confirm);
        QVERIFY(QMetaObject::invokeMethod(confirm, "cancel"));
        QVERIFY(!confirm->isVisible());
        QCOMPARE(m_window->activeFocusItem(), focused);
        QTest::keyClick(m_window.get(), Qt::Key_Right);
        QCOMPARE(rings(), QStringList{QStringLiteral("t1")});

        // Confirmed with the keyboard: the focused tile itself goes away, and
        // the arrows still work.
        QVERIFY(ask(1));
        QTRY_VERIFY(focusInside(confirm));
        QTest::keyClick(m_window.get(), Qt::Key_Tab);
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QVERIFY(!confirm->isVisible());
        QTRY_VERIFY(!tile(QStringLiteral("t1")));
        QTRY_VERIFY(focusInside(grid));
        QTest::keyClick(m_window.get(), Qt::Key_Left);
        QCOMPARE(rings(), QStringList{QStringLiteral("t0")});
        QVERIFY(QMetaObject::invokeMethod(m_app, "restoreCapture", Q_ARG(QVariant, 1)));
        QTRY_VERIFY(tile(QStringLiteral("t1")));
    }

    void aboutKeepsTabAndReturnsFocusToTheSetting()
    {
        openSettings(0);
        auto* control = settingsControl("SettingsToggle");
        QVERIFY(control);
        control->forceActiveFocus();
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openAbout", Q_ARG(QVariant, false)));
        verifyTabStaysInside(about());
        QTest::keyClick(m_window.get(), Qt::Key_Escape);
        QTRY_VERIFY(!about()->isVisible());
        QTRY_COMPARE(m_window->activeFocusItem(), control);
    }

    void settingsConfirmationReturnsFocus()
    {
        openSettings(7);
        auto* tile = settingsControl("SettingsActionTile");
        QVERIFY(tile);
        tile->forceActiveFocus();
        auto* reset = dialog("gamehq.settings.restore_all.title");
        QVERIFY(reset);
        QVERIFY(QMetaObject::invokeMethod(reset, "open"));
        verifyTabStaysInside(reset);
        QVERIFY(QMetaObject::invokeMethod(reset, "cancel"));
        QCOMPARE(m_window->activeFocusItem(), tile);

        // Restoring everything leaves the page; the cursor goes with it.
        QVERIFY(QMetaObject::invokeMethod(reset, "open"));
        QTRY_VERIFY(focusInside(reset));
        QTest::keyClick(m_window.get(), Qt::Key_Tab);
        QTest::keyClick(m_window.get(), Qt::Key_Return);
        QVERIFY(!reset->isVisible());
        QVERIFY(m_window->activeFocusItem());
        QCOMPARE(m_window->activeFocusItem()->property("label").toString(),
                 QStringLiteral("gamehq.settings.category.general"));
        QVERIFY(m_window->activeFocusItem()->property("selected").toBool());
    }

    void advancedStatusFollowsTheRealState()
    {
        const auto tile = [this](int index) {
            for (auto* strip : items("items"))
                if (QByteArray(strip->metaObject()->className()).startsWith("SettingsStatusStrip")) {
                    QVariant value = strip->property("items");
                    if (value.canConvert<QJSValue>())
                        value = value.value<QJSValue>().toVariant();
                    const QVariantMap item = value.toList().value(index).toMap();
                    return item.value("value").toString() + '|' + item.value("tone").toString();
                }
            return QString();
        };
        const auto restore = qScopeGuard([this] {
            m_app->setProperty("hdrState", QStringLiteral("inactive"));
            m_app->setProperty("unavailableCaptureRoots", QStringList());
            m_pump->setProperty("bufferState", ReplayBufferState::Stopped);
            m_pump->setProperty("capturePaused", false);
        });
        const int checks = m_app->property("healthChecks").toInt();
        openSettings(7);
        QVERIFY(m_app->property("healthChecks").toInt() > checks);

        QCOMPARE(tile(0), QStringLiteral("gamehq.settings.advanced.status.ready|success"));
        m_pump->setProperty("capturePaused", true);
        QCOMPARE(tile(0), QStringLiteral("gamehq.tray.status.capture.paused|warning"));
        m_pump->setProperty("bufferState", ReplayBufferState::Failed);
        QCOMPARE(tile(0), QStringLiteral("gamehq.notification.replay_failed.title|danger"));

        // An ordinary SDR screen is no fault.
        QCOMPARE(tile(1), QStringLiteral("gamehq.settings.advanced.hdr.inactive|neutral"));
        m_app->setProperty("hdrState", QStringLiteral("active"));
        QCOMPARE(tile(1), QStringLiteral("gamehq.settings.advanced.hdr.active|accent"));
        m_app->setProperty("hdrState", QStringLiteral("no_displays"));
        QCOMPARE(tile(1), QStringLiteral("no_displays|warning"));
        m_app->setProperty("hdrState", QStringLiteral("not_checked"));
        QCOMPARE(tile(1), QStringLiteral("not_checked|neutral"));

        QCOMPARE(tile(2), QStringLiteral("gamehq.settings.advanced.status.healthy|success"));
        m_app->setProperty("unavailableCaptureRoots", QStringList{QStringLiteral("X:\\Clips")});
        QCOMPARE(tile(2), QStringLiteral("gamehq.settings.input.relation.not_available|danger"));
    }

    // Every control Tab can reach has a name and a role for screen readers.
    void controlsAnnounceNameAndRole()
    {
        QStringList silent;
        const auto check = [&](const QString& where) {
            for (auto* item : items("activeFocusOnTab")) {
                if (!item->isVisible() || !item->isEnabled() || !item->property("activeFocusOnTab").toBool())
                    continue;
                auto* access = QAccessible::queryAccessibleInterface(item);
                if (!access || access->text(QAccessible::Name).isEmpty()
                    || access->role() == QAccessible::NoRole || access->role() == QAccessible::Client)
                    silent.append(where + ": " + QString::fromLatin1(item->metaObject()->className())
                                  + ' ' + item->objectName());
            }
        };
        check(QStringLiteral("gallery"));
        for (int page = 0; page < 9; ++page) {
            openSettings(page);
            check(QStringLiteral("settings %1").arg(page));
        }
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openAbout", Q_ARG(QVariant, false)));
        QCoreApplication::processEvents();
        check(QStringLiteral("about"));
        QVERIFY2(silent.isEmpty(), qPrintable('\n' + silent.join('\n')));
    }

    void controlsAnnounceTheirState()
    {
        const auto access = [](QQuickItem* item) { return QAccessible::queryAccessibleInterface(item); };
        click(row(category("all")));
        auto* clips = row(category("clips"));
        QVERIFY(clips);
        QCOMPARE(access(clips)->role(), QAccessible::ListItem);
        QVERIFY(!access(clips)->state().selected);
        QVERIFY(access(row(category("all")))->state().selected);
        QVERIFY(access(clips)->actionInterface());
        access(clips)->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
        QVERIFY(access(clips)->state().selected);
        click(row(category("all")));

        QCOMPARE(access(tile(QStringLiteral("t0")))->text(QAccessible::Name),
                 QStringLiteral("gamehq.gallery.capture_caption"));
        clickTile(QStringLiteral("t0"), 0);
        QVERIFY(access(tile(QStringLiteral("t0")))->state().selected);
        QVERIFY(!access(tile(QStringLiteral("t1")))->state().selected);

        // A setting is named by its row and says what it is set to.
        openSettings(0);
        auto* combo = settingsControl("SettingsCombo");
        QVERIFY(combo);
        QCOMPARE(access(combo)->role(), QAccessible::ComboBox);
        QCOMPARE(access(combo)->text(QAccessible::Name), QStringLiteral("gamehq.settings.language.label"));
        QCOMPARE(access(combo)->text(QAccessible::Description), combo->property("displayText").toString());
        auto* toggle = settingsControl("SettingsToggle");
        QVERIFY(toggle);
        QCOMPARE(access(toggle)->role(), QAccessible::CheckBox);
        QCOMPARE(access(toggle)->text(QAccessible::Name),
                 QStringLiteral("gamehq.settings.general.startup.windows.label"));
        QCOMPARE(bool(access(toggle)->state().checked), toggle->property("checked").toBool());
        // Switched by the screen reader, it is saved like a click.
        for (const QString& action : {QAccessibleActionInterface::toggleAction(),
                                      QAccessibleActionInterface::pressAction()}) {
            const bool before = toggle->property("checked").toBool();
            m_app->setProperty("written", QVariantList());
            access(toggle)->actionInterface()->doAction(action);
            QCOMPARE(toggle->property("checked").toBool(), !before);
            QCOMPARE(bool(access(toggle)->state().checked), !before);
            QCOMPARE(m_app->property("written").toList().size(), 1);
        }
        auto* slider = settingsControl("Slider");
        QVERIFY(slider);
        QCOMPARE(access(slider)->role(), QAccessible::Slider);
        QVERIFY(!access(slider)->text(QAccessible::Name).isEmpty());
        QCOMPARE(access(slider)->valueInterface()->currentValue().toDouble(),
                 slider->property("value").toDouble());
    }

    void helpShowsTheShortcutsInEffect()
    {
        m_input.shortcuts = {{QStringLiteral("global.toggle_overlay"), QStringLiteral("Ctrl+Alt+O")}};
        QVERIFY(QMetaObject::invokeMethod(m_window.get(), "openHelp"));
        const auto shown = [this](const QString& text) {
            for (auto* item : items("text"))
                if (item->isVisible() && item->property("text").toString() == text)
                    return true;
            return false;
        };
        QTRY_VERIFY(shown(QStringLiteral("Ctrl+Alt+O")));
        QVERIFY(shown(QStringLiteral("gamehq.input.model.unassigned")));   // no screenshot shortcut
        QVERIFY(!shown(QStringLiteral("Alt+Shift+G")));
        QTest::keyClick(m_window.get(), Qt::Key_Escape);
        QTRY_VERIFY(!m_window->property("helpOpen").toBool());
    }

    // Nothing opaque sits between the active skin's background and the content.
    void skinBackgroundIsVisible()
    {
        const auto useSkin = [this](const char* skin) {
            QVERIFY(QMetaObject::invokeMethod(m_app, "configChanged",
                                              Q_ARG(QString, QStringLiteral("theme.active_skin")),
                                              Q_ARG(QVariant, QString::fromLatin1(skin))));
        };
        useSkin("synthwave");
        // The gap between the window edge and the sidebar shows bare background.
        const auto edge = [this] { return m_window->grabWindow().pixelColor(6, 6); };
        QTRY_VERIFY2(edge().red() > 40 && edge().blue() > 90, qPrintable(edge().name()));
        useSkin("obsidian");
        QTRY_VERIFY(edge().red() < 40 && edge().blue() < 60);
    }

    // Alt+F4 on the viewer is the same as its close button.
    // The monitor under the window changes resolution or scale while the window
    // stays on it: the placement is checked again without waiting for a focus
    // change. In the background nothing moves until the window is used again.
    void monitorChangeRechecksThePlacement()
    {
        auto* placement = m_app->property("windowPlacement").value<QObject*>();
        QVERIFY(placement);
        const auto checks = [placement] { return placement->property("checks").toInt(); };
        QScreen* screen = m_window->screen();
        const QRect original = screen->geometry();
        const auto resize = [screen](const QRect& area) {
            QWindowSystemInterface::handleScreenGeometryChange(screen, area, area);
            QCoreApplication::processEvents();
        };
        const auto restore = qScopeGuard([&] { resize(original); m_window->requestActivate(); });
        m_window->requestActivate();
        QTRY_VERIFY(m_window->isActive());
        QTest::qWait(600);   // the check that activation itself schedules
        const int before = checks();

        resize(QRect(original.topLeft(), original.size() * 2));
        QTRY_COMPARE(checks(), before + 1);

        QWindow other;
        other.show();
        other.requestActivate();
        QTRY_VERIFY(!m_window->isActive());
        QTest::qWait(600);
        const int inBackground = checks();
        resize(original);
        QTest::qWait(600);
        QCOMPARE(checks(), inBackground);
        m_window->requestActivate();
        QTRY_COMPARE(checks(), inBackground + 1);
    }

    void nativeCloseCleansTheViewer()
    {
        click(tile(QStringLiteral("t1")));
        QVERIFY(m_viewer->isVisible());
        m_viewer->QWindow::close();
        QVERIFY(!m_viewer->isVisible());
        QCOMPARE(m_viewer->property("index").toInt(), -1);
        QTRY_VERIFY(!m_window->property("controllerFocusRestorePending").toBool());
        clickTile(QStringLiteral("t1"), 1);
    }
};

QTEST_MAIN(GalleryCursorTest)
#include "tst_gallerycursor.moc"
