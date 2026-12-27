#pragma once

#include "share/providers/DesktopHandoffProvider.h"

#include <functional>

namespace share
{

// Discord Desktop hand-off (plan t14). Privacy-first: GameHQ never signs in to
// Discord and uses no bot, webhook or user token. Discord has no documented
// "send this file" launch option, so the reliable path is: put the chosen
// capture on the clipboard, then start/focus the installed Discord, where the
// user pastes it into a chat. The outcome is `handed_off` (result detail
// "paste") when Discord was opened, `copied` when it could not be, and never
// `sent`.
class DiscordDesktopProvider : public DesktopHandoffProvider
{
    Q_OBJECT
public:
    // Puts the capture on the clipboard; returns false if that failed.
    using ClipboardWriter = std::function<bool(const Request& request)>;

    DiscordDesktopProvider(Locator locator, Launcher launcher, ClipboardWriter clipboard,
                           QObject* parent = nullptr);

    QString id() const override { return QStringLiteral("discord.desktop"); }
    QString displayName() const override { return QStringLiteral("Discord"); }
    QString iconSource() const override { return QStringLiteral(""); }   // Segoe Fluent: Chat
    QString availabilityReason() const override;
    QString privacyNotice() const override;

    // Parses the registered `discord` URL handler command line: the launcher
    // plus the "--processStart <exe>" pair that starts (or focuses) Discord.
    static Installation parseHandlerCommand(const QString& command);
    // Production locator: HKCU/HKLM `discord` handler, then the default
    // per-user install folder. Only accepts an existing Discord launcher.
    static Installation locateInstalled();
    // A launcher GameHQ may start: an existing absolute .exe named Update.exe
    // or Discord*.exe. The URL handler lives in HKCU, which any program of the
    // user can rewrite, so its target is checked rather than run blindly.
    static bool isDiscordLauncher(const QString& path);

protected:
    QString targetId() const override { return QStringLiteral("discord-desktop"); }
    void handOff(const Installation& install, const Request& request, Result& result) override;

private:
    ClipboardWriter m_clipboard;
};

} // namespace share
