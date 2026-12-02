// InputEngine: action dispatch - the scope the runtime resolves against, the
// action table that turns a fired action into its signal, and the
// navigation-repeat seam those handlers use. Split out of InputEngine.cpp and
// InputEngine.h (aud3-s3); the class itself is declared in InputEngine.h.
#include "input/InputEngine.h"

#include "input/ActionCatalog.h"
#include "input/BindingEditorModel.h"
#include "input/OverlayInputPolicy.h"

#include <QDebug>

#include <windows.h>

ActionCatalog::Scope InputEngine::primaryScope() const
{
    // Scope selection is decided in one place (input/OverlayInputPolicy.cpp)
    // so the overlay's routing contract is testable without a device.
    return OverlayInput::primaryScope(
        {m_overlayVisible, m_playbackActive, desktopCanReceiveInput()});
}

ActionCatalog::Scope InputEngine::fallbackScope() const
{
    return OverlayInput::fallbackScope(
        {m_overlayVisible, m_playbackActive, desktopCanReceiveInput()});
}

bool InputEngine::desktopCanReceiveInput() const
{
    if (!m_desktopFocused)
        return false;

    // Raw Input is registered with RIDEV_INPUTSINK, so button events arrive
    // even while a game owns focus. Treat QML's cached window.active only as
    // a hint and verify the real Win32 foreground window before emitting any
    // desktop-gallery action such as Cross -> lightbox.openAt().
    HWND foreground = GetForegroundWindow();
    if (!foreground)
        return false;

    DWORD processId = 0;
    GetWindowThreadProcessId(foreground, &processId);
    return processId == GetCurrentProcessId();
}

void InputEngine::dispatchAction(const QString& actionId, const QString& triggerCode,
                                 const QString& deviceGroup, const QString& deviceProfile)
{
    if (m_shuttingDown)
        return;
    // Read by the capture handlers below, which the dispatch table calls with
    // the trigger code alone. Set here rather than threaded through every
    // handler signature: dispatch is synchronous and single-threaded, so the
    // value cannot be overwritten between this line and the handler call.
    m_dispatchSource = CaptureRequest::sourceForDeviceGroup(deviceGroup);
    // The route travels with the action so a lasting effect can record where it
    // came from (the navigation repeat does), under exactly the same contract.
    m_dispatchGroup = deviceGroup;
    m_dispatchProfile = deviceProfile;
    m_bindingEditor->setLastFiredAction(actionId);
    if (const auto* action = ActionCatalog::find(actionId))
        setLastInput(action->label);

    // Dispatch table: every bindable action maps to a handler. When a new action
    // is added to ActionCatalog, a matching entry must appear below - a missing
    // entry compiles and runs but is a silent no-op (caught by the qWarning at
    // the end). The table is local-static: built once, never rebuilt. Each
    // handler is a captureless lambda declared inside this member function, so
    // it has the engine's own access to its private members.
    using Self = InputEngine;
    using Handler = void (*)(Self& engine, const QString& triggerCode);
    struct Entry { const char* actionId; Handler handler; };
    static const Entry table[] = {
        // Global
        { "global.screenshot", [](Self& e, const QString&) {
              emit e.screenshotRequested(CaptureRequest::create(e.m_dispatchSource)); } },
        { "global.save_replay", [](Self& e, const QString&) {
              emit e.replayRequested(CaptureRequest::create(e.m_dispatchSource)); } },
        { "global.toggle_overlay", [](Self& e, const QString&) { emit e.overlayToggleRequested(); } },
        { "global.toggle_desktop", [](Self& e, const QString&) { emit e.desktopWindowToggleRequested(); } },
        // Overlay
        { "overlay.navigate_left",  [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::overlayNavigate); } },
        { "overlay.navigate_right", [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::overlayNavigate); } },
        { "overlay.navigate_up",    [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::overlayNavigateVertical); } },
        { "overlay.navigate_down",  [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::overlayNavigateVertical); } },
        { "overlay.confirm",        [](Self& e, const QString&) { emit e.overlayConfirm(); } },
        { "overlay.back",           [](Self& e, const QString&) { emit e.overlayHideRequested(); } },
        { "overlay.favorite",       [](Self& e, const QString&) { emit e.overlayFavorite(); } },
        { "overlay.menu",           [](Self& e, const QString&) { emit e.overlayMenu(); } },
        { "overlay.sidebar_toggle", [](Self& e, const QString&) { emit e.overlaySidebarToggle(); } },
        { "overlay.game_prev",      [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::overlayGameStep); } },
        { "overlay.game_next",      [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::overlayGameStep); } },
        // Desktop
        { "desktop.navigate_left",  [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::desktopNavigate); } },
        { "desktop.navigate_right", [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::desktopNavigate); } },
        { "desktop.navigate_up",    [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::desktopNavigateVertical); } },
        { "desktop.navigate_down",  [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::desktopNavigateVertical); } },
        { "desktop.confirm",        [](Self& e, const QString&) { emit e.desktopConfirm(); } },
        { "desktop.back",           [](Self& e, const QString&) { emit e.desktopBack(); } },
        { "desktop.favorite",       [](Self& e, const QString&) { emit e.desktopFavorite(); } },
        { "desktop.menu",           [](Self& e, const QString&) { emit e.desktopMenu(); } },
        { "desktop.tab_prev",       [](Self& e, const QString&) { emit e.desktopTabStep(-1); } },
        { "desktop.tab_next",       [](Self& e, const QString&) { emit e.desktopTabStep(1); } },
        { "desktop.settings",       [](Self& e, const QString&) { emit e.desktopSettings(); } },
        // Zoom repeats while the trigger is held, like the nav buttons - holding
        // R2 should sweep the thumbnails up, not step once per pull.
        { "desktop.zoom_out",       [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::desktopZoom); } },
        { "desktop.zoom_in",        [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::desktopZoom); } },
        { "desktop.scroll_up",      [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::desktopScroll); } },
        { "desktop.scroll_down",    [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::desktopScroll); } },
        { "desktop.bulk_toggle",    [](Self& e, const QString&) { emit e.desktopBulkToggle(); } },
        // Playback
        { "playback.play_pause",    [](Self& e, const QString&) { emit e.playbackPlayPause(); } },
        { "playback.seek_back",     [](Self& e, const QString& tc) { e.startSignalRepeat(tc, -1, &Self::playbackSeek); } },
        { "playback.seek_forward",  [](Self& e, const QString& tc) { e.startSignalRepeat(tc,  1, &Self::playbackSeek); } },
        { "playback.frame_grab",    [](Self& e, const QString&) { emit e.frameGrabRequested(); } },
    };

    for (const auto& entry : table) {
        if (actionId == QLatin1String(entry.actionId)) {
            entry.handler(*this, triggerCode);
            return;
        }
    }

    qWarning().noquote()
        << QStringLiteral("Input: unknown action %1 — missing dispatch table entry?")
               .arg(actionId);
}

void InputEngine::startSignalRepeat(const QString& triggerCode, int direction,
                                    void (InputEngine::*signal)(int))
{
    startNavRepeat(triggerCode, direction, [this, signal](int d) { emit (this->*signal)(d); });
}

void InputEngine::startNavRepeat(const QString& triggerCode, int direction,
                                 std::function<void(int)> emitter)
{
    // The origin is the dispatch in progress (m_dispatchGroup/m_dispatchProfile);
    // a repeat started outside a dispatch belongs to no route.
    m_navRepeat.start(triggerCode, direction, std::move(emitter),
                      m_dispatchGroup, m_dispatchProfile);
}

void InputEngine::stopNavRepeatOnRelease(const QString& control)
{
    m_navRepeat.stopOnRelease(control);
}

void InputEngine::stopNavRepeat()
{
    m_navRepeat.stop();
}
