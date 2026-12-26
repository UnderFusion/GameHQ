#include "share/providers/DiscordDesktopProvider.h"

#include "localization/NativeText.h"

#include <QDir>
#include <QFileInfo>
#include <QDebug>

namespace share
{

namespace
{
// "--processStart" names the app Update.exe starts from its own folder: a
// bare executable name such as Discord.exe, DiscordPTB.exe or DiscordCanary.exe.
bool isPlainExecutableName(const QString& name)
{
    return !name.isEmpty() && QFileInfo(name).fileName() == name
        && !name.contains(QLatin1Char('\\'))
        && name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive);
}
} // namespace

DiscordDesktopProvider::DiscordDesktopProvider(Locator locator, Launcher launcher,
                                               ClipboardWriter clipboard, QObject* parent)
    : DesktopHandoffProvider(std::move(locator), std::move(launcher), parent)
    , m_clipboard(std::move(clipboard))
{
}

DiscordDesktopProvider::Installation DiscordDesktopProvider::parseHandlerCommand(const QString& command)
{
    Installation out;
    const QStringList args = handlerArguments(command);
    if (args.isEmpty())
        return out;
    out.executable = args.first();
    // Keep only "--processStart <exe>": it names the app the updater starts.
    // The URL placeholder after --process-start-args must not be passed on.
    for (int i = 1; i + 1 < args.size(); ++i) {
        if (args.at(i) == QLatin1String("--processStart")) {
            if (isPlainExecutableName(args.at(i + 1)))
                out.launchArgs << args.at(i) << args.at(i + 1);
            break;
        }
    }
    return out;
}

// Stable, PTB and Canary use the "Update.exe" launcher; newer builds may
// register the app executable (Discord*.exe) directly.
bool DiscordDesktopProvider::isDiscordLauncher(const QString& path)
{
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute() || !info.isFile())
        return false;
    const QString name = info.fileName();
    if (!name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        return false;
    return name.compare(QLatin1String("Update.exe"), Qt::CaseInsensitive) == 0
        || name.startsWith(QLatin1String("Discord"), Qt::CaseInsensitive);
}

DiscordDesktopProvider::Installation DiscordDesktopProvider::locateInstalled()
{
    const Installation registered = locateHandler(QStringLiteral("discord"), &parseHandlerCommand,
                                                  &isDiscordLauncher);
    if (registered.isValid())
        return registered;
    // Default per-user installer location (under %LOCALAPPDATA%).
    const QString local = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA"));
    if (!local.isEmpty()) {
        const QString update = local + QStringLiteral("/Discord/Update.exe");
        if (isDiscordLauncher(update))
            return { update, { QStringLiteral("--processStart"), QStringLiteral("Discord.exe") } };
    }
    return {};
}

QString DiscordDesktopProvider::availabilityReason() const
{
    if (availability() == Availability::Available)
        return {};
    return NativeText::get(
        //: Share destination is disabled because the Discord desktop app was not found.
        //% "Discord Desktop isn't installed."
        QT_TRID_NOOP("gamehq.share.discord_desktop.not_installed"),
        "Discord Desktop isn't installed.");
}

QString DiscordDesktopProvider::privacyNotice() const
{
    return NativeText::get(
        //: Shown under the Discord share destination. GameHQ only copies the file and opens Discord.
        //% "Copies the file and opens Discord so you can paste it. GameHQ never signs in to Discord."
        QT_TRID_NOOP("gamehq.share.discord_desktop.privacy"),
        "Copies the file and opens Discord so you can paste it. GameHQ never signs in to Discord.");
}

void DiscordDesktopProvider::handOff(const Installation& install, const Request& request,
                                     Result& result)
{
    // Without the clipboard there is nothing for the user to paste.
    if (!m_clipboard || !m_clipboard(request)) {
        result.outcome = Outcome::Failed;
        result.errorCode = QStringLiteral("clipboard_unavailable");
        return;
    }
    if (launch(install, install.launchArgs)) {
        qInfo() << "Share: copied the capture and opened Discord Desktop";
        result.outcome = Outcome::HandedOff;
        result.detail = QStringLiteral("paste");   // stable code: the user must paste
    } else {
        // The file is still on the clipboard, so the user can paste it into
        // an already-open Discord.
        qWarning() << "Share: Discord Desktop could not be started";
        result.outcome = Outcome::Copied;
        result.errorCode = QStringLiteral("launch_failed");
    }
}

} // namespace share
