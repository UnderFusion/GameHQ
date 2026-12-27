#include "share/providers/DesktopHandoffProvider.h"

#include <QDir>
#include <QProcess>
#include <QSettings>

#include <windows.h>
#include <shellapi.h>

namespace share
{

DesktopHandoffProvider::DesktopHandoffProvider(Locator locator, Launcher launcher, QObject* parent)
    : Provider(parent)
    , m_locator(std::move(locator))
    , m_launcher(std::move(launcher))
{
}

QStringList DesktopHandoffProvider::handlerArguments(const QString& command)
{
    QStringList out;
    const QString line = command.trimmed();
    // CommandLineToArgvW("") answers with this process's own path.
    if (line.isEmpty())
        return out;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(reinterpret_cast<LPCWSTR>(line.utf16()), &argc);
    if (!argv)
        return out;
    for (int i = 0; i < argc; ++i)
        out.append(QString::fromWCharArray(argv[i]));
    LocalFree(argv);
    if (!out.isEmpty())
        out.first() = QDir::cleanPath(QDir::fromNativeSeparators(out.first()));
    return out;
}

DesktopHandoffProvider::Installation
DesktopHandoffProvider::locateHandler(const QString& scheme,
                                      Installation (*parse)(const QString& command),
                                      bool (*accepts)(const QString& executable))
{
    for (const char* hive : { "HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE" }) {
        const QSettings reg(QLatin1String(hive) + QStringLiteral("\\Software\\Classes\\") + scheme
                                + QStringLiteral("\\shell\\open\\command"),
                            QSettings::NativeFormat);
        const QString command = reg.value(QStringLiteral("Default")).toString();
        if (command.isEmpty())
            continue;
        const Installation found = parse(command);
        if (accepts(found.executable))
            return found;
    }
    return {};
}

bool DesktopHandoffProvider::startDetached(const QString& program, const QStringList& args)
{
    // Lets an already-running app raise itself: only the foreground process
    // may grant that.
    AllowSetForegroundWindow(ASFW_ANY);
    return QProcess::startDetached(program, args);
}

DesktopHandoffProvider::Installation DesktopHandoffProvider::installation() const
{
    return m_locator ? m_locator() : Installation();
}

Availability DesktopHandoffProvider::availability() const
{
    return installation().isValid() ? Availability::Available : Availability::NotInstalled;
}

void DesktopHandoffProvider::requestTargets(const QString& queryId, const Request& request,
                                            const QString& query)
{
    Q_UNUSED(request);
    Q_UNUSED(query);
    // The app owns recipient selection; the one "target" is the app itself.
    Target t;
    t.id = targetId();
    t.kind = TargetKind::External;
    t.displayName = displayName();
    emit targetsReady(queryId, { t }, {});
}

void DesktopHandoffProvider::start(const Job& job, const Request& request, const Target& target)
{
    Q_UNUSED(target);
    Result r;
    r.jobId = job.id;
    const Installation install = installation();
    if (install.isValid()) {
        handOff(install, request, r);
    } else {
        r.outcome = Outcome::Failed;
        r.errorCode = QStringLiteral("not_installed");
    }
    emit jobFinished(r);
}

bool DesktopHandoffProvider::launch(const Installation& install, const QStringList& args) const
{
    return m_launcher && m_launcher(QDir::toNativeSeparators(install.executable), args);
}

} // namespace share
