#include "share/providers/TelegramDesktopProvider.h"

#include "localization/NativeText.h"

#include <QDir>
#include <QFileInfo>
#include <QDebug>

namespace share
{

namespace
{
bool isTelegramExecutable(const QString& path)
{
    // The tg:// handler lives in HKCU, which any program of the user can
    // rewrite: only an existing, absolute Telegram.exe is ever started.
    const QFileInfo info(path);
    return !path.isEmpty() && info.isAbsolute() && info.isFile()
        && info.fileName().compare(QLatin1String("Telegram.exe"), Qt::CaseInsensitive) == 0;
}
} // namespace

TelegramDesktopProvider::TelegramDesktopProvider(QObject* parent)
    : TelegramDesktopProvider(&TelegramDesktopProvider::locateInstalled,
                              &DesktopHandoffProvider::startDetached,
                              parent)
{
}

TelegramDesktopProvider::TelegramDesktopProvider(Locator locator, Launcher launcher, QObject* parent)
    : DesktopHandoffProvider(std::move(locator), std::move(launcher), parent)
{
}

TelegramDesktopProvider::Installation TelegramDesktopProvider::parseHandlerCommand(const QString& command)
{
    Installation out;
    const QStringList args = handlerArguments(command);
    if (args.isEmpty())
        return out;
    out.executable = args.first();
    // Keep only the profile selector: it decides which Telegram account data
    // (and running instance) receives the file. Everything after "--" is the
    // URL placeholder, which a hand-off must not pass on.
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QLatin1String("--"))
            break;
        if (args.at(i) == QLatin1String("-workdir") && i + 1 < args.size()) {
            out.launchArgs << args.at(i) << args.at(i + 1);
            ++i;
        }
    }
    return out;
}

TelegramDesktopProvider::Installation TelegramDesktopProvider::locateInstalled()
{
    const Installation registered = locateHandler(QStringLiteral("tg"), &parseHandlerCommand,
                                                  &isTelegramExecutable);
    if (registered.isValid())
        return registered;
    // Default per-user installer location (%APPDATA%\Telegram Desktop).
    const QString appData = QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA"));
    if (!appData.isEmpty()) {
        const QString exe = appData + QStringLiteral("/Telegram Desktop/Telegram.exe");
        if (isTelegramExecutable(exe))
            return { exe, {} };
    }
    return {};
}

QString TelegramDesktopProvider::availabilityReason() const
{
    if (availability() == Availability::Available)
        return {};
    return NativeText::get(
        //: Share destination is disabled because the Telegram desktop app was not found.
        //% "Telegram Desktop isn't installed."
        QT_TRID_NOOP("gamehq.share.telegram_desktop.not_installed"),
        "Telegram Desktop isn't installed.");
}

QString TelegramDesktopProvider::privacyNotice() const
{
    return NativeText::get(
        //: Shown under the Telegram share destination. GameHQ only opens Telegram with the file.
        //% "Opens Telegram to choose the chat. GameHQ never signs in to Telegram."
        QT_TRID_NOOP("gamehq.share.telegram_desktop.privacy"),
        "Opens Telegram to choose the chat. GameHQ never signs in to Telegram.");
}

void TelegramDesktopProvider::handOff(const Installation& install, const Request& request,
                                      Result& result)
{
    QStringList args = install.launchArgs;
    args << QStringLiteral("-sendpath") << QDir::toNativeSeparators(request.filePath());
    if (launch(install, args)) {
        qInfo() << "Share: handed the capture to Telegram Desktop";
        result.outcome = Outcome::HandedOff;
    } else {
        qWarning() << "Share: Telegram Desktop could not be started";
        result.outcome = Outcome::Failed;
        result.errorCode = QStringLiteral("launch_failed");
    }
}

} // namespace share
