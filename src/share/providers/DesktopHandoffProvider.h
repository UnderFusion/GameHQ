#pragma once

#include "share/ShareProvider.h"

#include <QString>
#include <QStringList>

#include <functional>

namespace share
{

// Shared base of the destinations that hand a capture to an installed desktop
// app (Telegram Desktop, Discord Desktop): finding the app through its URL
// handler, listing it as the one target and starting it. A subclass names its
// app, checks the executable and decides what exactly is handed over.
class DesktopHandoffProvider : public Provider
{
    Q_OBJECT
public:
    struct Installation
    {
        QString executable;
        QStringList launchArgs;   // the registered arguments worth keeping
        bool isValid() const { return !executable.isEmpty(); }
    };
    using Locator = std::function<Installation()>;
    // Starts a detached process; returns false if it could not start.
    using Launcher = std::function<bool(const QString& program, const QStringList& args)>;

    Capabilities capabilities() const override
    {
        return Capability::Image | Capability::Video | Capability::ExternalHandoff;
    }
    Availability availability() const override;
    int jobTimeoutMs() const override { return 15000; }

    void requestTargets(const QString& queryId, const Request& request,
                        const QString& query) override;
    void start(const Job& job, const Request& request, const Target& target) override;

    // Production launcher.
    static bool startDetached(const QString& program, const QStringList& args);

protected:
    DesktopHandoffProvider(Locator locator, Launcher launcher, QObject* parent);

    // Id of the single target: the app itself.
    virtual QString targetId() const = 0;
    // Hands `request` to the installed app and fills in the outcome.
    virtual void handOff(const Installation& install, const Request& request, Result& result) = 0;
    bool launch(const Installation& install, const QStringList& args) const;

    // The registered command line split into arguments, the executable first
    // and cleaned; empty for an empty command.
    static QStringList handlerArguments(const QString& command);
    // The first `scheme` URL handler (HKCU, then HKLM) whose parsed command
    // names an accepted executable. HKCU is writable by any program of the
    // user, so the target is checked rather than run blindly.
    static Installation locateHandler(const QString& scheme,
                                      Installation (*parse)(const QString& command),
                                      bool (*accepts)(const QString& executable));

private:
    Installation installation() const;

    Locator m_locator;
    Launcher m_launcher;
};

} // namespace share
