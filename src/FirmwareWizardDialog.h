// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
//
// FirmwareWizardDialog.h - guided end-user wizard for reading (backing up) and writing (flashing)
// firmware on Voyager CE calculators (HP-12C CE, HP-15C CE, HP-16C CE only).
#pragma once

#include "vc_flash.h"
#include "usb/SambaSerial.h"
#include <QDialog>
#include <QByteArray>
#include <QString>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QRadioButton;
class QStackedWidget;
class QThread;
class QTimer;

namespace vc {

class FirmwareWizardDialog : public QDialog {
    Q_OBJECT
public:
    enum class Mode { Read, Write };

    explicit FirmwareWizardDialog(Mode mode, int initialModel, QWidget *parent = nullptr);
    ~FirmwareWizardDialog() override;

    /// Called when the user clicks "Use this firmware in VoyagerCalc" after a successful Read.
    std::function<void(const QString &binPath)> onUseFirmware;

    void setCurrentFirmware(const QString &name, const QByteArray &data);
    static QString firmwareBackupDir();

protected:
    void closeEvent(QCloseEvent *e) override;

private:
    void buildUi();
    void goToPage(int idx);
    void updatePrepButtons();
    void pollPorts();
    void fixLinuxPermissions();
    void selectCurrentFirmware();
    void chooseBinFile();
    void revalidateSelectedFile();
    void startReadOperation();
    void startWriteOperation(bool restoringBackup);
    void finishOperation(bool ok, const QString &headline, const QString &detail);
    void appendLog(const QString &line);
    int selectedModel() const;
    QString selectedModelShort() const;
    QString selectedPortPath() const;

    Mode mode_;
    bool busy_ = false;
    bool writingLocked_ = false;

    QStackedWidget *stack_ = nullptr;
    QTimer *pollTimer_ = nullptr;

    // Page 0: Model & Preparation
    QRadioButton *rb12_ = nullptr;
    QRadioButton *rb15_ = nullptr;
    QRadioButton *rb16_ = nullptr;
    QCheckBox *chkBattery_ = nullptr;
    QPushButton *btnPrepNext_ = nullptr;

    // Page 1: Programming mode & Auto-detect
    QLabel *lblDetectStatus_ = nullptr;
    QComboBox *cmbPort_ = nullptr;
    QLabel *lblPortPicker_ = nullptr;
    QPushButton *btnAllowUsb_ = nullptr;
    QPushButton *btnDetectNext_ = nullptr;
    QString detectedPort_;
    QString detectedChipInfo_;
    bool detectedReady_ = false;
    QString deniedDevice_;

    // Page 2 (Write only): Pick & validate .bin
    QLabel *lblFilePath_ = nullptr;
    QLabel *lblFileInfo_ = nullptr;
    QLabel *lblFileWarn_ = nullptr;
    QCheckBox *chkOverrideChecksum_ = nullptr;
    QPushButton *btnUseCurrent_ = nullptr;
    QPushButton *btnPickBin_ = nullptr;
    QPushButton *btnStartWrite_ = nullptr;
    QString currentFwName_;
    QByteArray currentFwData_;
    bool usingCurrentFw_ = false;
    QString chosenBinPath_;
    QByteArray chosenBinData_;
    vc_flash_image_info chosenInfo_{};
    int chosenValidationRc_ = VC_FLASH_ERR_IMAGE;

    // Page 3: Progress & Result
    QLabel *lblOpTitle_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QLabel *lblOpResult_ = nullptr;
    QPlainTextEdit *logView_ = nullptr;
    QPushButton *btnShowFile_ = nullptr;
    QPushButton *btnUseFirmware_ = nullptr;
    QPushButton *btnRetryBackup_ = nullptr;
    QPushButton *btnDone_ = nullptr;

    QString savedFilePath_;
    QString lastBackupPath_;
    QByteArray lastBackupData_;
    bool lastBackupValid_ = false;
};

} // namespace vc
