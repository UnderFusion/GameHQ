#pragma once
#include "updates/ReleaseNotes.h"

#include <QString>
#include <QVariantList>

class LanguageManager;

// The bundled release notes in the current UI language, as the About window
// shows them. AppController forwards them to QML.
class ReleaseNotesProvider
{
public:
    explicit ReleaseNotesProvider(const LanguageManager* languages);

    // Loads the notes again after a language change.
    void reload();

    QString title() const;
    QString version() const { return m_notes.version(); }
    QString locale() const { return m_notes.locale(); }
    QVariantList sections() const { return m_notes.sections(); }
    QVariantList releases() const { return m_notes.releases(); }

private:
    const LanguageManager* m_languages;
    ReleaseNotes m_notes;
};
