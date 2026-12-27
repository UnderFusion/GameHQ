# Test coverage gaps (aud3-b3)

Modules from the aud3-b3 list, where each one is covered and what is still
missing. "Window-free" means it runs headless, opens no window, needs no device,
and does not touch the user's profile or registry.

| Module | Status | Where / why not |
|---|---|---|
| GameDetector::shouldCapture | Covered (new) | `tst_gamedetectorpolicy`: every `capture.mode`, the whitelist canonicalisation, `sameCaptureTarget`, the pure retention exits, the log-safe eligibility line. `current()` and window/process checks need a real foreground window and stay in `tst_captureacknowledgement`. |
| CaptureScanner | Covered (new + existing) | `tst_capturescanner` (roots, media suffixes, game/source inference, nested roots, tombstones) and `tst_capturefilesync` (hide/restore, settle window, async coalescing). |
| SettingsRouter | Covered (new) | `tst_settingsrouter` covers the capture-root keys and plain keys. Gap: the `startup.enabled` branch is not driven because it writes the user's `HKCU\...\Run` key; `tst_startupmanager` covers that logic. |
| SteamInputHelper | Covered (new) | `tst_steaminputhelper` uses injected providers and a fake `steamapps` tree. `SteamInputAdvice` rules are in `tst_steaminputadvice`. |
| AudioSourcePolicy | Covered (existing) | `tst_framepumpservice` (`resolve`, `effectiveSelection`, `isProcessLoopbackBuild`). |
| ToastModel | Covered (existing) | `tst_notificationcenter`, `tst_toastcaptureexclusion`, `tst_overlaynative`. |
| TrayIconRenderer | Covered (existing) | `tst_traystatus`, `tst_liveretranslation`. |
| UpdateService | Covered (existing) | `tst_updatediscovery`. |
| CurrentGameService | Covered (existing) | `tst_gamesessionpresets` (session identity and binding to the engine). |
| AudioCapture | Partly covered, no new test | `tst_segmentrecorder` drives it, but only through WASAPI loopback on the real default output device. A window-free unit test would first need a seam between the WASAPI client and the packet/format logic. |
| HwH264Encoder | Partly covered, no new test | Only a GPU/Media Foundation probe in `tst_captureacknowledgement`. Encoding needs a D3D11 device and a hardware MFT, and the class has no pure part to test without them. |
| ScreenshotService | Partly covered, no new test | `tst_captureacknowledgement` (WGC/GDI paths) and `tst_toastcaptureexclusion` / `tst_overlaylifetime`, all of which need an interactive desktop and real windows. The file naming and saving are not split out from capture, so they cannot be tested without a window. |
| FramePumpPipeline | Partly covered, no new test | `tst_captureacknowledgement` (mostly behind `GAMEHQ_TEST_WGC_NATIVE`) and `tst_segmentrecorder`. The worker is built around a live WGC frame pool, a D3D11 device and a target HWND. |
| ReplaySaveCoordinator | Partly covered, no new test | It is part of `FramePumpWorker`, not a standalone unit. `saveGuard` and `freezeRing` read the live pipe (HWND, input desktop, recorder ring), so they only run in the WGC-gated `tst_captureacknowledgement` and `tst_controllerclip_e2e`. Testing it without a window would need the preflight split out from `m_pipe` (a src refactor, out of scope for aud3-b3). |
