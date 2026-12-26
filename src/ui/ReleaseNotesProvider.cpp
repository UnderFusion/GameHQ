#include "ui/ReleaseNotesProvider.h"
#include "localization/LanguageManager.h"

#include <QDebug>

ReleaseNotesProvider::ReleaseNotesProvider(const LanguageManager* languages)
    : m_languages(languages)
{
    reload();
}

void ReleaseNotesProvider::reload()
{
    QString error;
    m_notes = ReleaseNotes::loadBundled(m_languages->effectiveLanguage(),
                                        *m_languages->localeRegistry(), &error);
    if (!error.isEmpty())
        qWarning() << "Release notes:" << error;
}

QString ReleaseNotesProvider::title() const
{
    //% "Release notes"
    return qtTrId("gamehq.release_notes.title");
}
