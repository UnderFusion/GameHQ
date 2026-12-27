#pragma once

#include "input/BindingRelation.h"
#include "input/BindingResolver.h"
#include "input/ControlId.h"
#include "storage/CaptureDatabase.h"

#include <QObject>
#include <QSet>
#include <QVariantList>
#include <functional>

class BindingRuntime;
class CaptureDatabase;

// QML-facing editor facade over the canonical binding resolver/runtime.
class BindingEditorModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString deviceGroup READ deviceGroup WRITE setDeviceGroup NOTIFY deviceGroupChanged)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY rowsChanged)
    Q_PROPERTY(bool pageOpen READ pageOpen WRITE setPageOpen NOTIFY pageOpenChanged)
    Q_PROPERTY(bool controllerSpecific READ controllerSpecific WRITE setControllerSpecific NOTIFY controllerSpecificChanged)
    Q_PROPERTY(bool controllerSpecificAvailable READ controllerSpecificAvailable NOTIFY controllerProfileChanged)
    Q_PROPERTY(QString controllerName READ controllerName NOTIFY controllerProfileChanged)
    Q_PROPERTY(bool captureActive READ captureActive NOTIFY captureChanged)
    Q_PROPERTY(QString capturePrompt READ capturePrompt NOTIFY captureChanged)
    Q_PROPERTY(bool conflictPending READ conflictPending NOTIFY conflictChanged)
    Q_PROPERTY(QString conflictMessage READ conflictMessage NOTIFY conflictChanged)
    Q_PROPERTY(bool compatibilityPending READ compatibilityPending NOTIFY compatibilityChanged)
    Q_PROPERTY(QString compatibilityMessage READ compatibilityMessage NOTIFY compatibilityChanged)
    // Binding notices live on their own channel. They must never be routed
    // through input.controllerWarning, which is reserved for HidHide/cloaked-pad
    // state — a key conflict overwriting a hidden-controller warning would hide
    // the one message the user cannot recover from on their own.
    Q_PROPERTY(QString relationNotice READ relationNotice NOTIFY relationNoticeChanged)
    Q_PROPERTY(QString relationKind READ relationKind NOTIFY relationNoticeChanged)
    Q_PROPERTY(QString validationError READ validationError NOTIFY relationNoticeChanged)
    Q_PROPERTY(QString lastFiredAction READ lastFiredAction NOTIFY lastFiredActionChanged)
    // True when the selected controller has a stable hardware identity and
    // pre-identity "any pad in this slot" override rows exist that the user
    // may want to promote to it. Promotion is always this explicit action —
    // slot rows are never silently rewritten or broadened.
    Q_PROPERTY(bool legacyCopyAvailable READ legacyCopyAvailable NOTIFY rowsChanged)
    // --- Edit Assignment dialog -------------------------------------------
    // A draft, not a live binding: nothing reaches the database until save().
    // The dialog is the only place a gesture or a combination can be chosen,
    // which is why the draft carries the whole pattern rather than just a
    // captured trigger.
    Q_PROPERTY(bool editorOpen READ editorOpen NOTIFY editorChanged)
    Q_PROPERTY(QString editorActionLabel READ editorActionLabel NOTIFY editorChanged)
    Q_PROPERTY(QString editorScopeLabel READ editorScopeLabel NOTIFY editorChanged)
    Q_PROPERTY(int editorSlot READ editorSlot NOTIFY editorChanged)
    Q_PROPERTY(QString editorTriggerKind READ editorTriggerKind NOTIFY editorChanged)
    Q_PROPERTY(QString editorTriggerLabel READ editorTriggerLabel NOTIFY editorChanged)
    Q_PROPERTY(QString editorFirstControlLabel READ editorFirstControlLabel NOTIFY editorChanged)
    Q_PROPERTY(QString editorSecondControlLabel READ editorSecondControlLabel NOTIFY editorChanged)
    Q_PROPERTY(QString editorTriggerHint READ editorTriggerHint NOTIFY editorChanged)
    // "idle" | "first" | "second" — capture mode is explicit, so controller
    // navigation keeps working until the user asks to record a button.
    Q_PROPERTY(QString editorCaptureStep READ editorCaptureStep NOTIFY editorChanged)
    Q_PROPERTY(QString editorGestureKind READ editorGestureKind NOTIFY editorChanged)
    Q_PROPERTY(int editorTapCount READ editorTapCount NOTIFY editorChanged)
    Q_PROPERTY(int editorHoldMs READ editorHoldMs NOTIFY editorChanged)
    Q_PROPERTY(bool editorGestureLocked READ editorGestureLocked NOTIFY editorChanged)
    Q_PROPERTY(bool editorCombinationAvailable READ editorCombinationAvailable NOTIFY editorChanged)
    Q_PROPERTY(bool editorCanSave READ editorCanSave NOTIFY editorChanged)
    Q_PROPERTY(QString editorNotice READ editorNotice NOTIFY editorChanged)
    Q_PROPERTY(QString editorNoticeKind READ editorNoticeKind NOTIFY editorChanged)
public:
    // Registers `chord` for actionId/slot with the OS, or releases the slot when
    // `chord` is empty. Returns false and fills `reason` when Windows refuses
    // the chord. Injected by InputEngine; left null in tests that do not care
    // about global hotkeys, and never called for non-keyboard device groups.
    using HotkeyApply = std::function<bool(const QString& actionId, int slot,
                                           const QString& chord, QString* reason)>;
    // Persists one override row. Swappable so a test can force the DB half of
    // the transaction to fail without corrupting a real database.
    using PersistRow = std::function<bool(const BindingOverrideRow& row)>;

    BindingEditorModel(CaptureDatabase* database, BindingRuntime* runtime,
                       std::function<void()> reloadRuntime, QObject* parent = nullptr);

    void setHotkeyApply(HotkeyApply apply);
    void setGlobalChordValidator(std::function<QString(const QString&)> validator);
    void setPersistRow(PersistRow persist);

    // ---------------------------------------------------------------- cpo-p06
    // One (action, slot) change the preset layer must apply. The editor never
    // decides WHICH preset owns a target - that stays MappingPresetModel's
    // provenance rule - it only says what the user asked for.
    struct PresetEdit
    {
        QString actionId;
        int slot = 1;
        QString triggerCode;
        QString activation = QStringLiteral("press");
        int holdMs = 0;
        bool unbound = false;
        int tapCount = 1;
        bool remove = false;
    };
    // The preset write sink. When wired (production), every editor write lands
    // in a named preset - adopt-and-mask included - and no new
    // binding_overrides rows are created by normal editing. Unset in legacy
    // harnesses, which keep the override path.
    using PresetSink = std::function<bool(const QVector<PresetEdit>& edits)>;
    void setPresetSink(PresetSink sink);
    // The preset the page has open for editing (MappingPresetModel::
    // editingPresetId()). With a preset open, the rows, conflict checks and
    // inherited gestures read THAT preset's table - the same table its writes
    // land in - instead of whatever the runtime serves right now (a game's
    // preset, or another assignment). `live` says whether the runtime serves
    // it on this route, which gates the Win32 hotkey half of a write. An empty
    // presetId keeps the runtime view (no preset yet: the first edit adopts).
    struct EditSource
    {
        QString presetId;
        QVector<MappingPresetRow> rows;
        bool live = false;
    };
    using EditSourceProvider = std::function<EditSource(const QString& deviceGroup,
                                                        const QString& deviceProfile)>;
    void setEditSourceProvider(EditSourceProvider provider);
    // The edited preset or the served tables changed outside the editor.
    void refreshRows() { invalidateRows(); }
    // The cpo-c05 pin as the preset layer sees it: the explicitly selected
    // controller profile, or empty while editing is shared (group-wide).
    QString pinnedProfile() const
    {
        return m_controllerSpecific ? m_controller.fingerprint : QString();
    }
    // True while an open draft, an active capture or a confirmation prompt
    // (conflict/compatibility) would be lost or resolved into another preset
    // by a preset operation, so MappingPresetModel refuses instead of
    // discarding it.
    bool pendingEdit() const
    {
        return m_editorOpen || m_captureActive || m_conflictPending || m_compatibilityPending;
    }

    QString deviceGroup() const { return m_deviceGroup; }
    void setDeviceGroup(const QString& group);
    // Built on demand, so rows nobody looks at cost no database read.
    QVariantList rows() const;
    // The page that shows the rows is on screen. While it is not, a change is
    // only remembered; opening the page announces it.
    bool pageOpen() const { return m_pageOpen; }
    void setPageOpen(bool open);
    bool controllerSpecific() const { return m_controllerSpecific; }
    void setControllerSpecific(bool specific);
    bool controllerSpecificAvailable() const { return !m_controller.fingerprint.isEmpty(); }
    QString controllerName() const { return m_controller.displayName; }
    QString displayedControllerProfile() const { return m_controller.fingerprint; }
    bool captureActive() const { return m_captureActive; }
    QString capturePrompt() const { return m_capturePrompt; }
    bool conflictPending() const { return m_conflictPending; }
    QString conflictMessage() const { return m_conflictMessage; }
    bool compatibilityPending() const { return m_compatibilityPending; }
    QString compatibilityMessage() const { return m_compatibilityMessage; }
    QString relationNotice() const { return m_relationNotice; }
    QString relationKind() const { return m_relationKind; }
    QString validationError() const { return m_validationError; }
    QString lastFiredAction() const { return m_lastFiredAction; }

    Q_INVOKABLE void beginCapture(const QString& actionId, int slot);
    Q_INVOKABLE void cancelCapture();
    Q_INVOKABLE void clearBinding(const QString& actionId, int slot);
    Q_INVOKABLE void resetBinding(const QString& actionId, int slot);
    Q_INVOKABLE void resetAction(const QString& actionId);
    Q_INVOKABLE void resetCurrentProfile();
    Q_INVOKABLE void resetAllBindings();
    Q_INVOKABLE void confirmConflict();
    Q_INVOKABLE void dismissConflict();
    Q_INVOKABLE void dismissRelationNotice();
    // Re-opens capture for the same action/slot so the user can pick another
    // trigger without hunting for the row again ("Choose another" in the dialog).
    Q_INVOKABLE void retryConflictCapture();
    Q_INVOKABLE void confirmCompatibility();
    Q_INVOKABLE void dismissCompatibility();
    Q_INVOKABLE void retryCompatibilityCapture();
    bool legacyCopyAvailable() const;
    Q_INVOKABLE void copyLegacyOverridesToController();

    bool editorOpen() const { return m_editorOpen; }
    QString editorActionLabel() const { return m_editorActionLabel; }
    QString editorScopeLabel() const { return m_editorScopeLabel; }
    int editorSlot() const { return m_editorSlot; }
    QString editorTriggerKind() const { return m_editorTriggerKind; }
    QString editorTriggerLabel() const;
    QString editorFirstControlLabel() const { return controlLabel(m_editorFirstControl); }
    QString editorSecondControlLabel() const { return controlLabel(m_editorSecondControl); }
    QString editorTriggerHint() const;
    QString editorCaptureStep() const { return m_editorCaptureStep; }
    QString editorGestureKind() const { return m_editorGesture.activationCode(); }
    int editorTapCount() const { return m_editorGesture.tapCount; }
    int editorHoldMs() const { return m_editorGesture.holdMs; }
    bool editorGestureLocked() const;
    bool editorCombinationAvailable() const { return m_deviceGroup == QLatin1String("controller"); }
    bool editorCanSave() const;
    QString editorNotice() const { return m_editorNotice; }
    QString editorNoticeKind() const { return m_editorNoticeKind; }

    Q_INVOKABLE void openAssignmentEditor(const QString& actionId, int slot);
    Q_INVOKABLE void closeAssignmentEditor();
    Q_INVOKABLE void setEditorTriggerKind(const QString& kind);
    Q_INVOKABLE void beginTriggerCapture(int step = 1);
    Q_INVOKABLE void cancelTriggerCapture();
    Q_INVOKABLE void setEditorGesture(const QString& kind, int tapCount, int holdMs);
    Q_INVOKABLE void saveAssignment();
    // A control the backends have actually delivered this session. The dialog
    // uses it to say "your controller never sent this button" instead of
    // guessing from a hardware list that is always out of date.
    Q_INVOKABLE bool controlWasObserved(const QString& controlId) const;
    void noteObservedControl(const QString& controlId);
    // The keyboard shortcuts in effect now, by action id; an action without one
    // is left out. Unlike `rows` this never shows a preset being edited.
    Q_INVOKABLE QVariantMap keyboardShortcuts() const;

    bool captureInput(const QString& deviceGroup, const QString& triggerCode,
                      const QString& displayLabel);
    // Fourth notice tier. Raised when a backend knows a physical button exists
    // but cannot deliver it as a logical control — the GameSir case, where the
    // pad's capture button never reaches us. No producer is wired yet; the
    // backend that can tell the difference arrives with the GameInput work.
    void reportUnsupportedInput(const QString& displayLabel);
    void setControllerProfile(const ControlId::DeviceProfile& profile);
    // The same physical controller was re-identified under a new logical id.
    // A pin on the old id follows it; any other pin is left alone.
    void rekeyController(const QString& previousFingerprint, const QString& fingerprint);
    void setLastFiredAction(const QString& actionId);

public slots:
    void retranslate();

signals:
    void editorChanged();
    void deviceGroupChanged();
    void rowsChanged();
    void pageOpenChanged();
    void controllerSpecificChanged();
    void controllerProfileChanged();
    void captureChanged();
    void conflictChanged();
    void compatibilityChanged();
    void relationNoticeChanged();
    void lastFiredActionChanged();

private:
    struct PendingChange {
        BindingResolver::Binding target;
        QVector<BindingResolver::Binding> conflicts;
        bool hasConversion = false;
        BindingResolver::Binding conversionSource;
        BindingResolver::Binding conversionTarget;
        // The editor context the change was computed in. Confirming after any
        // of these moved (device group, profile, open preset, whether the
        // route serves it) would resolve the draft in another preset's table,
        // so such a confirmation is cancelled instead.
        QString presetId;
        bool live = true;
    };

    QString selectedProfile() const;
    EditSource editSource(const QString& deviceGroup, const QString& deviceProfile) const;
    // The table the editor shows and checks against: the open preset's, or the
    // runtime's when none is open.
    QVector<BindingResolver::Binding> editedBindings(const QString& deviceGroup,
                                                     const QString& deviceProfile) const;
    BindingResolver::Gesture editedGesture(const QString& deviceGroup,
                                           const QString& deviceProfile,
                                           const QString& actionId, int slot) const;
    // False while the open preset is not what the runtime serves: nothing live
    // changes, so no OS hotkey may be claimed or released for it.
    bool editTargetIsLive() const;
    void invalidateRows();
    QVariantList buildRows() const;
    void refreshCapturePrompt();
    void refreshLastFiredAction();
    PendingChange pendingChangeFor(const BindingResolver::Binding& target) const;
    // True while the context a prompt was raised in is still the current one.
    bool pendingContextMatches(const PendingChange& change) const;
    bool conversionCanApply(const BindingResolver::Binding& target,
                            const BindingResolver::Binding& press,
                            const QVector<BindingResolver::Binding>& effective,
                            BindingResolver::Binding* converted) const;
    bool applyChange(const PendingChange& change);
    bool persistRowsAtomically(const QVector<BindingOverrideRow>& rows);
    // True when this binding owns a Win32 global hotkey, i.e. the only rows the
    // OS half of the transaction applies to.
    bool isGlobalHotkey(const BindingResolver::Binding& binding) const;
    bool persist(const BindingOverrideRow& row);
    // Clears one row through the same seam `persist` uses: preset content when
    // the sink is wired, a legacy override row otherwise.
    bool clearRow(const QString& deviceGroup, const QString& deviceProfile,
                  const QString& actionId, int slot);
    void reloadAndRefresh();
    // Post-write refresh, chosen by where the write actually landed (cpo-p06
    // review blocker 3). A preset-sink batch is published by the sink's own
    // transaction, which already asked the engine for the safe cpo-p05 switch
    // (refreshResolvedPreset); running the legacy reload afterwards would
    // re-read binding_overrides the change never touched and invalidate live
    // gestures for nothing. Only writes to real legacy rows reload the runtime.
    void refreshAfterWrite();
    QString formatTrigger(const BindingResolver::Binding& binding) const;
    QString formatBinding(const BindingResolver::Binding& binding) const;
    QString formatGestureBadge(const BindingResolver::Binding& binding) const;
    QString formatEffectiveGesture(const GestureSpec& gesture) const;
    void setRelationNotice(const QString& kindId, const QString& text);
    QString noticeTextFor(BindingRelation::Kind kind,
                          const BindingResolver::Binding& target,
                          const BindingResolver::Binding& partner,
                          const QString& displayLabel) const;
    QString conflictMessageFor(const BindingResolver::Binding& target,
                               const BindingResolver::Binding& partner,
                               const QString& displayLabel) const;
    QString compatibilityMessageFor(const PendingChange& change,
                                    const QString& displayLabel) const;
    static QString gestureLabel(const BindingResolver::Binding& binding);
    static QString scopeLabel(ActionCatalog::Scope scope);
    bool editorCaptureInput(const QString& deviceGroup, const QString& triggerCode);
    void refreshEditorNotice();
    TriggerSpec editorTrigger() const;
    BindingResolver::Binding editorBinding() const;
    QString controlLabel(const QString& controlId) const;

    CaptureDatabase* m_database = nullptr;
    BindingRuntime* m_runtime = nullptr;
    std::function<void()> m_reloadRuntime;
    HotkeyApply m_hotkeyApply;
    std::function<QString(const QString&)> m_validateGlobalChord;
    PersistRow m_persistRow;
    PresetSink m_presetSink;
    EditSourceProvider m_editSourceProvider;
    QString m_deviceGroup = QStringLiteral("controller");
    bool m_pageOpen = false;
    mutable QVariantList m_rows;
    mutable bool m_rowsStale = true;
    bool m_rowsChangePending = false;   // rows changed while the page was closed
    bool m_controllerSpecific = false;
    ControlId::DeviceProfile m_controller;   // the controller the editor shows
    bool m_captureActive = false;
    QString m_captureActionId;
    int m_captureSlot = 1;
    QString m_capturePrompt;
    bool m_conflictPending = false;
    QString m_conflictMessage;
    bool m_compatibilityPending = false;
    QString m_compatibilityMessage;
    QString m_relationNotice;
    QString m_relationKind = QStringLiteral("none");
    QString m_validationError;
    PendingChange m_pending;
    QString m_lastFiredActionId;
    QString m_lastFiredAction;

    bool m_editorOpen = false;
    QString m_editorActionId;
    QString m_editorActionLabel;
    QString m_editorScopeLabel;
    int m_editorSlot = 1;
    QString m_editorTriggerKind = QStringLiteral("single");
    QString m_editorCaptureStep = QStringLiteral("idle");
    QString m_editorFirstControl;
    QString m_editorSecondControl;
    GestureSpec m_editorGesture;
    QString m_editorNotice;
    QString m_editorNoticeKind = QStringLiteral("none");
    QSet<QString> m_observedControls;
};
