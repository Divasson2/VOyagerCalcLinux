// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
//
// MainWindow.h - the window, its menus and everything the app does around the calculator (AppModel.swift,
// ProgramDocModel.swift, MainViews.swift, VoyagerCalcApp.swift): firmware, keys and latches, model chooser,
// memory files with the trial-load check and confirmations, program notes, PDF / text export, the USB link,
// "Fix USB Permissions", drag and drop. Every dialog goes through `Prompts`, so tests can answer them.
#pragma once
#include "EngineWorker.h"
#include "PdfExport.h"
#include "ProgramDocument.h"
#include "Stores.h"
#include "Modules.h"
#include "MatrixEditor.h"
#include "BackWindow.h"
#include "Manz15C.h"
#include "ProgramText.h"
#include <map>
#include <deque>
#include <vector>
#include "usb/CalculatorLink.h"
#include "usb/HidTransport.h"
#include <QMainWindow>
#include <QDialog>
#include <QPointer>
#include <QSet>
#include <functional>

class QAction;
class QActionGroup;
class QFrame;
class QLabel;
class QMenu;
class QPushButton;
class QSplitter;
class QStackedWidget;
class QThread;
class QTimer;

namespace vc {

class CalculatorWidget;
class InspectorPanel;
class PasteProgramDialog;

class WelcomeWidget;

/// Something that clears the calculator's memory, waiting for the user's confirmation.
struct PendingAction {
    enum Kind { SwitchModel, MemoryReset, LoadMemory, LoadMemoryAnyway, SwitchThenLoad, ActivateModule, ResetModuleMemory } kind = SwitchModel;
    int variant = 0;
    std::vector<int> images;    // firmware images, so 15.2 on triple firmware is named 15.2
    bool keepsMemory = false;   // HP-16C Enhanced (E9E9): each mode keeps its own memory
    QByteArray data;
    QString source, reason;
    QString moduleId, moduleName;
    QString title() const;
    QString message() const;
    QString backupTitle() const;
    QString confirmTitle() const;
};

/// "Write to Calculator", after the calculator's own memory was read and backed up.
struct PendingWrite {
    QByteArray memory;
    QString emulatorModel;                // "HP-16C"
    std::vector<int> calculatorModels;    // variants the calculator's memory fits (empty: unknown)
    QString backup;                       // path of the backup file
    bool needs152 = false;
    QString layoutNote;          // 16C: slots of the emulator and of the connected calculator
    QString calculatorModel() const;
    bool matches() const { return calculatorModel() == emulatorModel; }
    QString title() const;
    QString message() const;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    /// Every question and message of the app. Defaults use Qt's dialogs; tests replace them.
    struct Prompts {
        std::function<int(const PendingAction &)> confirm;            // 0 cancel, 1 go on, 2 save a backup first
        std::function<bool(const PendingWrite &)> confirmWrite;
        std::function<void(const QString &)> error, notice;
        std::function<QString(const QString &fileKind, const QString &filter)> openFile;
        std::function<QString(const QString &suggestedName, const QString &filter)> saveFile;
        std::function<bool(const QString &)> askFixPermissions;       // offered with the "no access" message
        std::function<void(MatrixEditor::Hooks &)> matrixHooks;
        std::function<bool(PasteProgramDialog &)> pasteDialog;                              // 0.7.8 tests: fill in the Paste Program Text dialog; true = Insert
        std::function<bool(const QString &title, const QString &message)> confirmEdit;     // 0.7.8: registers lost, undo over later changes: true = go on
        std::function<bool(const QString &title, const QString &message)> confirmImport;   // File ▸ Import Program (.15c)…: true = import       // tests: replace the clipboard / paste preview of the Matrix Editor
    };
    Prompts prompts;

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // firmware
    void launch();                                    // the remembered firmware, if any
    void chooseFirmware();
    bool openFirmwareFile(const QString &path);
    void startFirmware(const QByteArray &data, const QString &name, bool remember);

    // state
    bool isRunning() const { return running_; }
    bool isStarting() const { return starting_; }
    bool isSwitching() const { return switching_; }
    bool isStock() const { return fw_.stock(); }
    const FirmwareDetails &firmware() const { return fw_; }
    const DisplaySnapshot &snapshot() const { return snap_; }
    EngineWorker *worker() const { return worker_; }
    CalculatorWidget *calculator() const { return calc_; }
    InspectorPanel *inspector() const { return inspector_; }
    /// View ▸ Show Calculator Back and its window (nullptr until first shown); for tests.
    QAction *backAction() const { return actBack_; }
    BackWindow *backWindow() const { return backWindow_; }
    void showCalculatorBack();
    /// Key `keys` on the calculator (the inspector's context menus), then refresh the display and the inspector.
    void performKeys(const std::vector<int> &keys);
    bool hasInspector() const { return fw_.capabilities & VC_CAP_INSPECT; }
    bool hasMemoryFiles() const { return fw_.capabilities & VC_CAP_MEMORY; }
    const ProgramDocument &programDoc() const { return doc_; }
    QString memoryFileName() const { return memoryFileName_; }
    QMenu *menu(const QString &title) const;
    Paper paper() const { return paper_; }

    // window size memory (see updateInspectorVisibility)
    void saveWindowSettings();                        // geometry + whether the flyout was open + its width (also done on close)
    int inspectorWidth() const { return inspectorWidth_; }
    bool windowRestoreSettled() const { return !restorePending_; }
    static QRect screenAreaOverride;                  // tests: pretend the available screen area is this (null: the real screen)

    // keys
    void press(int code);
    void release(int code);
    void pressLegend(int code, int shift);
    void toggleLatch(int code);
    void releaseLatchedKeys();
    void togglePower();
    void perform(KeyChord c);
    const QSet<int> &pressedKeys() const { return pressed_; }
    const QSet<int> &latchedKeys() const { return latchedShown_; }

    // model, memory, notes
    void chooseModel(int variant);
    // HP-15C application modules
    const std::optional<CalcModule> &activeModule() const { return activeModule_; }
    void activateModule(const QString &moduleId);
    void deactivateModule(bool restoreNormal = true);
    void resetModuleMemory();
    void openModuleManual();
    void openModulesFolder();
    void cycleModel();                                // 12/15/16 badge: next loaded model, no dialog
    void confirm(const PendingAction &a);
    void openMemory();
    void openMemoryFile(const QString &path);
    void saveMemory(std::function<void()> after = nullptr, const QString &suggestedBaseName = QString(), std::function<void()> onCancel = nullptr);
    void offerMemory(const QByteArray &data, const QString &source, int explicitLayout = -1);
    int memory16Target() const;                 // 0.7.7: inspector-layout choice if physical, else the firmware layout
    QString memoryImportStatus() const { return memoryImportStatus_; }
    bool canUndoMemoryImport() const;
    void undoMemoryImport();
    void chooseInspectorLayout(int layout);     // VC_MEM16_*; 0 follows the firmware. Decoding only.
    void setConnected16Layout(int layout);      // VC_MEM16_*; 0 = unknown (block a 16C write)
    void resetCalculator();
    void openProgramInfo();
    void openNotes();
    void openNotesFile(const QString &path);
    void saveNotes();
    void exportPdf();
    void exportText();
    void clearNotes();
    void clearAllNotes(bool forgetStored);       // 0.6.9: reset / model switch / another firmware
    QString memorySaveEnding() const;
    void setComment(const QString &text, int step);
    void fetchProgram(std::function<void(std::shared_ptr<const InspectorSnapshot>)> done);
    ProgramDocumentContent documentContent(const InspectorSnapshot &s);

    // USB
    void readFromCalculator();
    void writeToCalculator();
    void saveCalculatorMemoryToFile();
    void fixUsbPermissions();
    void readFirmwareFromCalculator();
    void writeFirmwareToCalculator();
    void showUsbLog();
    bool linkBusy() const { return !linkStatus_.isEmpty(); }
    /// Tests: no long pauses on the fake calculator, no settle time after a write, and the About text instead of a dialog.
    bool usbFast = false;
    int usbSettleMs = 5000;
    std::function<void(const QString &)> aboutHook;
    /// Replace the transport (tests use a fake calculator).
    std::function<std::unique_ptr<HidTransport>()> makeTransport;

    void showAbout();
    void saveStateNow(bool turnBackOn = false);
    void setShowInspector(bool on);
    void setShowKeyHelp(bool on);
    void setLegendClicks(bool on);                    // View ▸ Click f/g Labels (on by default)
    void setKeyClick(bool on);                        // View ▸ Key Click Sound (off by default)
    bool keyClick() const { return keyClick_; }
    void openMatrixEditor();                          // Calculator ▸ Matrix Editor… (15C)
    MatrixEditor *matrixEditor() const { return matrixEditor_; }
    // 0.7.2: Torsten Manz HP-15C Simulator program files (15C only)
    void importManzProgram();                         // File ▸ Import Program (.15c)…
    void importManzFile(const QString &path);
    void exportManzProgram();                         // File ▸ Export Program (.15c)…
    bool isImportingProgram() const { return importingProgram_; }
    QAction *importProgramAction() const { return actImportPrg_; }
    QAction *exportProgramAction() const { return actExportPrg_; }
    void setPaper(Paper p);
    void editComment(int step);

    // 0.7.8: program editing on the HP-15C and HP-16C (stock and 206). Every change builds the whole new program and keys it
    // in through the firmware (ProgramEntry.h); a failure leaves the memory as it was. 20 levels of Undo / Redo.
    bool canEditProgram() const;
    bool isEditingProgram() const { return editingProgram_; }
    void copyProgramSteps(int first, int last, bool simulatorText = false);
    void cutProgramSteps(int first, int last);
    void deleteProgramSteps(int first, int last);
    void pasteProgram(int after);                     // the clipboard: straight in when it reads cleanly, else the dialog
    void pasteProgramText(int after, const QString &text = QString());   // Edit ▸ Paste Program Text…
    void insertProgramFiles(int after, QStringList paths = {});         // Edit ▸ Insert Program File(s)…
    void undoProgramEdit();
    void redoProgramEdit();
    int programUndoDepth() const { return int(undo_.size()); }
    int programRedoDepth() const { return int(redo_.size()); }
    static constexpr int kProgramUndoLevels = 20;

protected:
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    void buildMenus();
    void updateMenus();
    void rebuildModelMenu();
    void rebuildModulesMenu();
    void rebuildKeysMenu();
    void stopEngine();
    void onBooted(bool ok, const QString &message, const QString &note, const FirmwareDetails &d);
    void onDisplay(const DisplaySnapshot &s);
    void onInspector(std::shared_ptr<const InspectorSnapshot> s);
    void applyLatch(const std::vector<KeyLatch::Action> &actions);
    void switchModel(int v, std::function<void()> then = nullptr);
    void backupThenConfirm(const PendingAction &a);
    void performActivateModule(const QString &moduleId);
    void performResetModuleMemory();
    void showError(const QString &m);
    void showNotice(const QString &m);
    void stockUnavailable(const QString &what);
    void programChanged(const InspectorSnapshot &s);
    void findSidecar(const QString &memoryPath);
    void memoryLoaded();
    void saveDataAs(const QString &kind, const QString &defaultName, const QString &filter, const QByteArray &data, const QString &defaultExt,
                    std::function<void(const QString &)> done = nullptr, bool exactDefaultName = false, std::function<void()> onCancel = nullptr);
    QString documentModelName() const;
    void storeNotes();
    void loadStoredNotes();
    void setBusy(const QString &status, int watchMs = 25000);
    void usbRun(const QString &status, std::function<std::function<void()>(CalculatorLink &)> work);
    void linkFailed(const LinkError &e);
    void linkFailedMessage(const QString &m, bool offerFix);
    void updateInspectorVisibility();
    void restoreWindowGeometry();
    void fitWindowToScreen();
    void resizeWindowBy(int dw);
    void trimSideBars(int sideSpace);
    QRect availableArea() const;
    int shown(int code) const { return code == 35 ? 25 : code; }
    const Model &model() const;

    // widgets
    QStackedWidget *stack_;
    WelcomeWidget *welcome_;
    QSplitter *split_;
    CalculatorWidget *calc_;
    InspectorPanel *inspector_;
    QLabel *busy_;
    QMenu *fileMenu_ = nullptr, *calcMenu_ = nullptr, *modelMenu_ = nullptr, *modulesMenu_ = nullptr, *keysMenu_ = nullptr, *usbMenu_ = nullptr;
    QAction *actOpen_, *actSave_, *actInfo_, *actOpenNotes_, *actSaveNotes_, *actPdf_, *actText_, *actClear_, *actInspector_, *actKeyHelp_, *actBack_ = nullptr, *actLegend_ = nullptr, *actClick_ = nullptr, *actMatrix_ = nullptr, *actImportPrg_ = nullptr, *actExportPrg_ = nullptr,
            *actPower_, *actReset_, *actRead_, *actWrite_, *actSaveCalc_, *actFix_, *actA4_, *actLetter_, *actRelease_;
    QActionGroup *modelGroup_ = nullptr, *modulesGroup_ = nullptr;
    std::optional<CalcModule> activeModule_;

    // engine
    QThread *thread_ = nullptr;
    EngineWorker *worker_ = nullptr;
    bool running_ = false, starting_ = false, switching_ = false, rememberAfterBoot_ = false;
    QString pendingName_;
    FirmwareDetails fw_;
    std::map<int, QByteArray> modeMemory_;            // per-model 2 KB images when firmware would clear memory
    QString firmwareName_;
    QByteArray firmwareData_;
    DisplaySnapshot snap_;
    std::shared_ptr<const InspectorSnapshot> inspection_;
    QSet<int> pressed_, latchedShown_;
    KeyLatch latch_;
    int lastModelSeen_ = 0;

    // notes
    ProgramDocument doc_;
    QString notesPath_, memoryFileName_, memoryFileCandidate_;
    std::optional<std::pair<ProgramDocument, QString>> pendingSidecar_;
    std::vector<QString> lastProgramKeys_;
    std::vector<ProgramLine> docLines_;
    ExportNameMemory exportNames_;
    QPointer<QDialog> usbLogWindow_;
    Paper paper_ = Paper::A4;
    bool showInspector_ = false, keyClick_ = false;
    QPointer<MatrixEditor> matrixEditor_;
    QPointer<BackWindow> backWindow_;
    int currentModel() const;
    bool importingProgram_ = false;
    std::optional<Manz15CProgram> importedManz_;     // the last imported file (keeps USER "u" markers and unknown notes for the export)
    bool restorePending_ = true;                      // the restored window has not met its first layout yet
    bool savedHadInspector_ = false;                  // the saved window size already included the flyout
    int inspectorWidth_ = 340;                        // the flyout's own width, remembered separately

    // 0.7.6: automatic 16C layout import, and the note that offers Undo Load
    int inspectorLayout_ = VC_MEM16_NONE;
    int connectedLayout_ = VC_MEM16_NONE;
    QString memoryImportStatus_;
    struct MemoryUndo {
        QByteArray data;
        int variant = 0;
        QString firmwareId;
        ProgramDocument doc;
        QString notesPath;
        QString memoryFile;
    };
    std::optional<MemoryUndo> memoryUndo_;
    QFrame *importBar_ = nullptr;
    QLabel *importLabel_ = nullptr;
    QPushButton *undoLoad_ = nullptr;
    void refreshImportStatus();

    // 0.7.8: program editing
    struct ProgramEdit {
        QByteArray before, after;    // the whole memory before and right after the edit
        ProgramDocument docBefore, docAfter;
        int variant = 0;
        QString firmwareId, what;
    };
    std::deque<ProgramEdit> undo_, redo_;
    bool editingProgram_ = false;
    QAction *actUndoPrg_ = nullptr, *actRedoPrg_ = nullptr, *actCopySteps_ = nullptr, *actCopyManz_ = nullptr, *actCutSteps_ = nullptr,
            *actPasteSteps_ = nullptr, *actDeleteSteps_ = nullptr, *actPasteText_ = nullptr, *actInsertFiles_ = nullptr;
    void applyProgramEdit(const std::vector<ProgStep> &program, const QString &what, int selFirst, int selLast, const QString &notice);
    void restoreProgramEdit(bool undo);
    void forgetProgramEdits();
    void showComments();
    std::vector<ProgStep> currentSteps(const InspectorSnapshot &s) const;
    int editModel() const;

    // usb
    QString linkStatus_;
    int linkTicket_ = 0;
    QTimer *watchdog_ = nullptr;
    std::function<void()> afterBackup_;
    QAction *actReadFw_ = nullptr, *actWriteFw_ = nullptr;
};

}  // namespace vc
