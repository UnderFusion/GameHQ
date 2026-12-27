#pragma once

#include "share/providers/DesktopHandoffProvider.h"

namespace share
{

// Telegram Desktop hand-off (plan t12). Privacy-first: GameHQ never signs in
// to Telegram. It starts the installed Telegram Desktop with its documented
// `-sendpath <file>` option, which opens Telegram's own "choose a chat" box
// for exactly the chosen capture; the user picks the recipient and sends in
// Telegram. The outcome is therefore always `handed_off`, never `sent`.
class TelegramDesktopProvider : public DesktopHandoffProvider
{
    Q_OBJECT
public:
    explicit TelegramDesktopProvider(QObject* parent = nullptr);
    TelegramDesktopProvider(Locator locator, Launcher launcher, QObject* parent = nullptr);

    QString id() const override { return QStringLiteral("telegram.desktop"); }
    QString displayName() const override { return QStringLiteral("Telegram"); }
    QString iconSource() const override { return QStringLiteral("\uE724"); }   // Segoe Fluent: Send
    QString availabilityReason() const override;
    QString privacyNotice() const override;

    // Parses a registered `tg` URL handler command line, e.g.
    //   "C:\...\Telegram.exe" -workdir "D:\TG" -- "%1"
    // into the executable and the profile arguments worth keeping.
    static Installation parseHandlerCommand(const QString& command);
    // Production locator: HKCU/HKLM `tg` handler, then the default per-user
    // install folder. Only accepts an existing Telegram.exe.
    static Installation locateInstalled();

protected:
    QString targetId() const override { return QStringLiteral("telegram-desktop"); }
    void handOff(const Installation& install, const Request& request, Result& result) override;
};

} // namespace share
