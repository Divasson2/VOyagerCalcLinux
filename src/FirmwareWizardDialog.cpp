// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "FirmwareWizardDialog.h"
#ifndef _WIN32
#include "usb/UsbPermissions.h"
#endif

#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cstring>

namespace vc {

QString FirmwareWizardDialog::firmwareBackupDir() {
    QString docs = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (docs.isEmpty()) docs = QDir::homePath();
    QDir d(docs);
    QString sub = d.filePath(QStringLiteral("VoyagerCalc Backups/Firmware"));
    QDir().mkpath(sub);
    return sub;
}

static QString uniqueFilePath(const QString &dir, const QString &stem, const QString &ext) {
    QDir d(dir);
    QString p = d.filePath(stem + ext);
    int n = 1;
    while (QFileInfo::exists(p)) {
        p = d.filePath(QStringLiteral("%1-%2%3").arg(stem).arg(n++).arg(ext));
    }
    return p;
}

FirmwareWizardDialog::FirmwareWizardDialog(Mode mode, int initialModel, QWidget *parent)
    : QDialog(parent), mode_(mode) {
    setWindowTitle(mode_ == Mode::Read
                       ? QStringLiteral("Read Firmware from Calculator")
                       : QStringLiteral("Write Firmware to Calculator"));
    setMinimumSize(620, 500);
    setModal(true);
    buildUi();

    if (initialModel == 12) rb12_->setChecked(true);
    else if (initialModel == 16) rb16_->setChecked(true);
    else rb15_->setChecked(true);

    pollTimer_ = new QTimer(this);
    pollTimer_->setInterval(1000);
    connect(pollTimer_, &QTimer::timeout, this, &FirmwareWizardDialog::pollPorts);

    updatePrepButtons();
    goToPage(0);
}

FirmwareWizardDialog::~FirmwareWizardDialog() {
    if (pollTimer_) pollTimer_->stop();
}

void FirmwareWizardDialog::closeEvent(QCloseEvent *e) {
    if (writingLocked_) {
        e->ignore();
        QMessageBox::warning(this, QStringLiteral("Writing Firmware"),
                             QStringLiteral("Please wait until firmware writing and verification finish. "
                                            "Do not close VoyagerCalc or unplug the cable while writing."));
        return;
    }
    QDialog::closeEvent(e);
}

void FirmwareWizardDialog::buildUi() {
    auto *root = new QVBoxLayout(this);
    stack_ = new QStackedWidget(this);
    root->addWidget(stack_, 1);

    // ---- Page 0: Model & Preparation ----
    auto *p0 = new QWidget(this);
    auto *l0 = new QVBoxLayout(p0);
    auto *title0 = new QLabel(mode_ == Mode::Read
                                  ? QStringLiteral("<b>Step 1 — Choose Calculator Model (Read / Backup Firmware)</b>")
                                  : QStringLiteral("<b>Step 1 — Prepare Calculator &amp; Battery Check (Write Firmware)</b>"));
    title0->setWordWrap(true);
    l0->addWidget(title0);

    auto *grpModel = new QGroupBox(QStringLiteral("Voyager CE Calculator Model (HP-12C / 15C / 16C CE only)"));
    auto *lm = new QHBoxLayout(grpModel);
    rb12_ = new QRadioButton(QStringLiteral("HP-12C CE"));
    rb15_ = new QRadioButton(QStringLiteral("HP-15C CE"));
    rb16_ = new QRadioButton(QStringLiteral("HP-16C CE"));
    lm->addWidget(rb12_);
    lm->addWidget(rb15_);
    lm->addWidget(rb16_);
    grpModel->setVisible(mode_ == Mode::Read);
    l0->addWidget(grpModel);

    auto *lblCable = new QLabel(QStringLiteral(
        "<p>Connect the USB programming cable to your computer and to the 6-pin programming connector "
        "inside the calculator's battery compartment.</p>"
        "<p><b>Safety guarantee:</b> VoyagerCalc only reads or writes the 112 KB firmware area "
        "(<code>0x04000–0x1FFFF</code>). The calculator's built-in bootloader (<code>0x00000–0x03FFF</code>) "
        "is never touched, erased, or unlocked.</p>"));
    lblCable->setWordWrap(true);
    l0->addWidget(lblCable);

    if (mode_ == Mode::Write) {
        auto *grpBatt = new QGroupBox(QStringLiteral("Mandatory Fresh-Battery Check"));
        auto *lb = new QVBoxLayout(grpBatt);
        auto *lblBattNote = new QLabel(QStringLiteral(
            "Weak batteries can cause a brown-out while writing flash memory. "
            "Fit two fresh CR2032 batteries (≥ 3.0 V) before proceeding."));
        lblBattNote->setWordWrap(true);
        chkBattery_ = new QCheckBox(QStringLiteral("I have fitted fresh batteries (≥ 3.0 V) in the calculator"));
        connect(chkBattery_, &QCheckBox::toggled, this, &FirmwareWizardDialog::updatePrepButtons);
        lb->addWidget(lblBattNote);
        lb->addWidget(chkBattery_);
        l0->addWidget(grpBatt);
    }

    l0->addStretch(1);
    auto *nav0 = new QHBoxLayout();
    auto *btnCancel0 = new QPushButton(QStringLiteral("Cancel"));
    connect(btnCancel0, &QPushButton::clicked, this, &QDialog::reject);
    btnPrepNext_ = new QPushButton(QStringLiteral("Next: Enter Programming Mode →"));
    btnPrepNext_->setDefault(true);
    connect(btnPrepNext_, &QPushButton::clicked, this, [this] { goToPage(1); });
    nav0->addWidget(btnCancel0);
    nav0->addStretch(1);
    nav0->addWidget(btnPrepNext_);
    l0->addLayout(nav0);
    stack_->addWidget(p0);

    // ---- Page 1: Programming Mode & Auto-Detect ----
    auto *p1 = new QWidget(this);
    auto *l1 = new QVBoxLayout(p1);
    auto *title1 = new QLabel(QStringLiteral("<b>Step 2 — Put the Calculator in Programming Mode</b>"));
    l1->addWidget(title1);

    auto *stepsBox = new QGroupBox(QStringLiteral("Follow these 3 steps on the programming cable box"));
    auto *ls = new QVBoxLayout(stepsBox);
    auto *lblSteps = new QLabel(QStringLiteral(
        "<ol>"
        "<li>Press and <b>hold ERASE</b> on the cable box.</li>"
        "<li>While still holding ERASE, press and hold <b>RESET</b> for about 1 second, then release <b>RESET</b>.</li>"
        "<li>Release <b>ERASE</b>.</li>"
        "</ol>"
        "<p><i>The calculator screen will stay blank — this is normal in programming mode.</i></p>"));
    lblSteps->setWordWrap(true);
    ls->addWidget(lblSteps);
    l1->addWidget(stepsBox);

    lblDetectStatus_ = new QLabel(QStringLiteral("Waiting for calculator in programming mode (USB 03EB:6124)…"));
    lblDetectStatus_->setWordWrap(true);
    lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #888; border-radius: 6px; }"));
    l1->addWidget(lblDetectStatus_);

    auto *portRow = new QHBoxLayout();
    lblPortPicker_ = new QLabel(QStringLiteral("Port:"));
    cmbPort_ = new QComboBox();
    lblPortPicker_->setVisible(false);
    cmbPort_->setVisible(false);
    portRow->addWidget(lblPortPicker_);
    portRow->addWidget(cmbPort_, 1);
    l1->addLayout(portRow);

    btnAllowUsb_ = new QPushButton(QStringLiteral("Allow USB Access (Install Linux Permission Rule)…"));
    btnAllowUsb_->setVisible(false);
    connect(btnAllowUsb_, &QPushButton::clicked, this, &FirmwareWizardDialog::fixLinuxPermissions);
    l1->addWidget(btnAllowUsb_);

    l1->addStretch(1);
    auto *nav1 = new QHBoxLayout();
    auto *btnBack1 = new QPushButton(QStringLiteral("← Back"));
    connect(btnBack1, &QPushButton::clicked, this, [this] { goToPage(0); });
    btnDetectNext_ = new QPushButton(mode_ == Mode::Read
                                         ? QStringLiteral("Read Firmware Now →")
                                         : QStringLiteral("Next: Choose Firmware File →"));
    btnDetectNext_->setEnabled(false);
    connect(btnDetectNext_, &QPushButton::clicked, this, [this] {
        pollTimer_->stop();
        if (mode_ == Mode::Read) startReadOperation();
        else goToPage(2);
    });
    nav1->addWidget(btnBack1);
    nav1->addStretch(1);
    nav1->addWidget(btnDetectNext_);
    l1->addLayout(nav1);
    stack_->addWidget(p1);

    // ---- Page 2 (Write only): Pick & Validate .bin ----
    auto *p2 = new QWidget(this);
    auto *l2 = new QVBoxLayout(p2);
    l2->addWidget(new QLabel(QStringLiteral("<b>Step 3 — Choose &amp; Verify Firmware File (.bin)</b>")));

    auto *pickRow = new QHBoxLayout();
    lblFilePath_ = new QLabel(QStringLiteral("No firmware loaded in VoyagerCalc — choose a .bin file."));
    lblFilePath_->setWordWrap(true);
    btnUseCurrent_ = new QPushButton(QStringLiteral("Use Current Firmware"));
    btnUseCurrent_->setVisible(false);
    connect(btnUseCurrent_, &QPushButton::clicked, this, &FirmwareWizardDialog::selectCurrentFirmware);
    btnPickBin_ = new QPushButton(QStringLiteral("Choose .bin File…"));
    connect(btnPickBin_, &QPushButton::clicked, this, &FirmwareWizardDialog::chooseBinFile);
    pickRow->addWidget(lblFilePath_, 1);
    pickRow->addWidget(btnUseCurrent_);
    pickRow->addWidget(btnPickBin_);
    l2->addLayout(pickRow);

    lblFileInfo_ = new QLabel();
    lblFileInfo_->setWordWrap(true);
    l2->addWidget(lblFileInfo_);

    lblFileWarn_ = new QLabel();
    lblFileWarn_->setWordWrap(true);
    lblFileWarn_->setVisible(false);
    l2->addWidget(lblFileWarn_);

    chkOverrideChecksum_ = new QCheckBox(
        QStringLiteral("Advanced: I know the CE checksum is missing/wrong and want to write anyway"));
    chkOverrideChecksum_->setVisible(false);
    connect(chkOverrideChecksum_, &QCheckBox::toggled, this, &FirmwareWizardDialog::revalidateSelectedFile);
    l2->addWidget(chkOverrideChecksum_);

    auto *lblSummary = new QLabel(QStringLiteral(
        "<p><b>Before writing:</b> VoyagerCalc will automatically read and save a timestamped backup "
        "of your calculator's current firmware to <i>Documents/VoyagerCalc Backups/Firmware/</i>. "
        "Only the 112 KB firmware region is written; the built-in bootloader is never touched.</p>"));
    lblSummary->setWordWrap(true);
    l2->addWidget(lblSummary);

    l2->addStretch(1);
    auto *nav2 = new QHBoxLayout();
    auto *btnBack2 = new QPushButton(QStringLiteral("← Back"));
    connect(btnBack2, &QPushButton::clicked, this, [this] { goToPage(1); });
    btnStartWrite_ = new QPushButton(QStringLiteral("Backup & Write Firmware Now"));
    btnStartWrite_->setEnabled(false);
    connect(btnStartWrite_, &QPushButton::clicked, this, [this] { startWriteOperation(false); });
    nav2->addWidget(btnBack2);
    nav2->addStretch(1);
    nav2->addWidget(btnStartWrite_);
    l2->addLayout(nav2);
    stack_->addWidget(p2);

    // ---- Page 3: Progress & Result ----
    auto *p3 = new QWidget(this);
    auto *l3 = new QVBoxLayout(p3);
    lblOpTitle_ = new QLabel(QStringLiteral("<b>Working…</b>"));
    l3->addWidget(lblOpTitle_);

    progress_ = new QProgressBar();
    progress_->setRange(0, 100);
    l3->addWidget(progress_);

    lblOpResult_ = new QLabel();
    lblOpResult_->setWordWrap(true);
    l3->addWidget(lblOpResult_);

    logView_ = new QPlainTextEdit();
    logView_->setReadOnly(true);
    logView_->setMaximumBlockCount(400);
    l3->addWidget(logView_, 1);

    auto *nav3 = new QHBoxLayout();
    btnShowFile_ = new QPushButton(QStringLiteral("Show File"));
    btnShowFile_->setVisible(false);
    connect(btnShowFile_, &QPushButton::clicked, this, [this] {
        if (!savedFilePath_.isEmpty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(savedFilePath_).absolutePath()));
    });
    btnUseFirmware_ = new QPushButton(QStringLiteral("Use this firmware in VoyagerCalc"));
    btnUseFirmware_->setVisible(false);
    connect(btnUseFirmware_, &QPushButton::clicked, this, [this] {
        if (onUseFirmware && !savedFilePath_.isEmpty()) onUseFirmware(savedFilePath_);
        accept();
    });
    btnRetryBackup_ = new QPushButton(QStringLiteral("Write the Backup Again"));
    btnRetryBackup_->setVisible(false);
    connect(btnRetryBackup_, &QPushButton::clicked, this, [this] {
        startWriteOperation(true);
    });
    btnDone_ = new QPushButton(QStringLiteral("Close"));
    btnDone_->setEnabled(false);
    connect(btnDone_, &QPushButton::clicked, this, &QDialog::accept);
    nav3->addWidget(btnShowFile_);
    nav3->addWidget(btnUseFirmware_);
    nav3->addWidget(btnRetryBackup_);
    nav3->addStretch(1);
    nav3->addWidget(btnDone_);
    l3->addLayout(nav3);
    stack_->addWidget(p3);
}

void FirmwareWizardDialog::goToPage(int idx) {
    stack_->setCurrentIndex(idx);
    if (idx == 1) {
        detectedReady_ = false;
        btnDetectNext_->setEnabled(false);
        pollPorts();
        pollTimer_->start();
    } else {
        pollTimer_->stop();
    }
}

void FirmwareWizardDialog::updatePrepButtons() {
    bool ok = (mode_ == Mode::Read) || (chkBattery_ && chkBattery_->isChecked());
    btnPrepNext_->setEnabled(ok);
}

int FirmwareWizardDialog::selectedModel() const {
    if (rb12_->isChecked()) return VC_FLASH_MODEL_12C;
    if (rb16_->isChecked()) return VC_FLASH_MODEL_16C;
    return VC_FLASH_MODEL_15C;
}

QString FirmwareWizardDialog::selectedModelShort() const {
    if (rb12_->isChecked()) return QStringLiteral("HP-12C-CE");
    if (rb16_->isChecked()) return QStringLiteral("HP-16C-CE");
    return QStringLiteral("HP-15C-CE");
}

QString FirmwareWizardDialog::selectedPortPath() const {
    if (cmbPort_->isVisible() && cmbPort_->currentIndex() >= 0)
        return cmbPort_->currentData().toString();
    return detectedPort_;
}

void FirmwareWizardDialog::pollPorts() {
    const SambaScanResult scan = scanSambaPorts();
    btnAllowUsb_->setVisible(false);
    deniedDevice_.clear();

    if (scan.sambaPorts.isEmpty()) {
        detectedReady_ = false;
        detectedPort_.clear();
        lblPortPicker_->setVisible(false);
        cmbPort_->setVisible(false);
        btnDetectNext_->setEnabled(false);
        if (scan.normalModeDetected) {
            lblDetectStatus_->setText(QStringLiteral(
                "<b>Calculator detected in normal mode (HID 03F0:1341).</b><br>"
                "It is not in programming mode yet — please repeat steps 1–3 above (hold ERASE, press RESET, release ERASE)."));
            lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #c98a00; background: #fff8e1; color: #5c3d00; border-radius: 6px; }"));
        } else {
            lblDetectStatus_->setText(QStringLiteral(
                "Waiting for calculator in programming mode (USB 03EB:6124)…<br>"
                "Follow steps 1–3 above on the cable box."));
            lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #888; border-radius: 6px; }"));
        }
        return;
    }

    // Check permission denied (Linux)
    for (const auto &p : scan.sambaPorts) {
        if (p.permissionDenied) {
            deniedDevice_ = p.path;
            detectedReady_ = false;
            btnDetectNext_->setEnabled(false);
            btnAllowUsb_->setVisible(true);
            lblDetectStatus_->setText(QStringLiteral(
                "<b>Calculator found in programming mode at %1, but access was denied.</b><br>"
                "Click <b>Allow USB Access</b> below to install the Linux permission rule.").arg(p.path));
            lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #c98a00; background: #fff8e1; color: #5c3d00; border-radius: 6px; }"));
            return;
        }
    }

    // Multiple ports -> show picker
    const bool multi = scan.sambaPorts.size() > 1;
    lblPortPicker_->setVisible(multi);
    cmbPort_->setVisible(multi);
    if (multi) {
        const QString prev = cmbPort_->currentData().toString();
        cmbPort_->clear();
        int idx = 0;
        for (int i = 0; i < scan.sambaPorts.size(); ++i) {
            cmbPort_->addItem(scan.sambaPorts[i].label, scan.sambaPorts[i].path);
            if (scan.sambaPorts[i].path == prev) idx = i;
        }
        cmbPort_->setCurrentIndex(idx);
    }

    const QString portPath = multi ? cmbPort_->currentData().toString() : scan.sambaPorts.first().path;
    if (detectedReady_ && detectedPort_ == portPath) return; // already probed & verified

    // Probe SAM-BA and verify ATSAM4LC2C chip ID
    SambaSerialPort serial;
    QString openErr;
    if (!serial.open(portPath, &openErr)) {
        detectedReady_ = false;
        btnDetectNext_->setEnabled(false);
        lblDetectStatus_->setText(QStringLiteral("Found %1, opening… (%2)").arg(portPath, openErr));
        return;
    }

    vc_flash_port vt = serial.vtable();
    vc_flash_dev dev{};
    char err[256] = {0};
    int rc = vc_flash_connect(&vt, &dev, err, sizeof err);
    serial.close();

    if (rc == VC_FLASH_OK) {
        detectedReady_ = true;
        detectedPort_ = portPath;
        detectedChipInfo_ = QStringLiteral("SAM-BA %1 | CHIPID 0x%2 (ATSAM4LC2C OK)")
                                .arg(QString::fromLatin1(dev.samba_version))
                                .arg(dev.cidr, 8, 16, QLatin1Char('0')).toUpper();
        lblDetectStatus_->setText(QStringLiteral(
            "<b>Calculator found in programming mode!</b><br>"
            "Port: <code>%1</code> — Chip: <b>ATSAM4LC2C (128 KB) verified</b><br>"
            "<small>%2</small>").arg(portPath, detectedChipInfo_));
        lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #2e7d32; background: #e8f5e9; color: #1b5e20; border-radius: 6px; }"));
        btnDetectNext_->setEnabled(true);
    } else {
        detectedReady_ = false;
        btnDetectNext_->setEnabled(false);
        lblDetectStatus_->setText(QStringLiteral("<b>Detected %1, but could not verify chip:</b><br>%2")
                                      .arg(portPath, QString::fromUtf8(err)));
        lblDetectStatus_->setStyleSheet(QStringLiteral("QLabel { padding: 10px; border: 1px solid #c62828; background: #ffebee; color: #b71c1c; border-radius: 6px; }"));
    }
}

void FirmwareWizardDialog::fixLinuxPermissions() {
#ifndef _WIN32
    auto res = vc::fixPermissions(deniedDevice_);
    if (res.ok) {
        QMessageBox::information(this, QStringLiteral("USB Permissions Updated"), res.message);
        pollPorts();
    } else {
        QMessageBox::warning(this, QStringLiteral("USB Permissions"), res.message);
    }
#endif
}

void FirmwareWizardDialog::setCurrentFirmware(const QString &name, const QByteArray &data) {
    currentFwName_ = name;
    currentFwData_ = data;
    if (mode_ == Mode::Write && !data.isEmpty() && chosenBinData_.isEmpty()) {
        selectCurrentFirmware();
    }
}

void FirmwareWizardDialog::selectCurrentFirmware() {
    if (currentFwData_.isEmpty()) return;
    chosenBinPath_ = QStringLiteral("Current VoyagerCalc firmware: %1").arg(currentFwName_.isEmpty() ? QStringLiteral("(loaded)") : currentFwName_);
    chosenBinData_ = currentFwData_;
    usingCurrentFw_ = true;
    revalidateSelectedFile();
}

void FirmwareWizardDialog::chooseBinFile() {
    QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Choose Firmware File (.bin)"),
        firmwareBackupDir(), QStringLiteral("Firmware files (*.bin);;All files (*)"));
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, QStringLiteral("Cannot Open File"),
                             QStringLiteral("Could not open %1: %2").arg(path, f.errorString()));
        return;
    }
    chosenBinPath_ = QFileInfo(path).fileName();
    chosenBinData_ = f.readAll();
    usingCurrentFw_ = false;
    revalidateSelectedFile();
}

void FirmwareWizardDialog::revalidateSelectedFile() {
    if (chosenBinData_.isEmpty()) {
        btnStartWrite_->setEnabled(false);
        btnUseCurrent_->setVisible(!currentFwData_.isEmpty());
        btnPickBin_->setText(QStringLiteral("Choose .bin File…"));
        return;
    }
    lblFilePath_->setText(chosenBinPath_);
    btnUseCurrent_->setVisible(!usingCurrentFw_ && !currentFwData_.isEmpty());
    btnPickBin_->setText(QStringLiteral("Choose Another .bin File…"));

    chosenValidationRc_ = vc_flash_validate_image(
        reinterpret_cast<const uint8_t *>(chosenBinData_.constData()),
        static_cast<size_t>(chosenBinData_.size()),
        VC_FLASH_MODEL_ANY, &chosenInfo_);

    lblFileInfo_->setText(QStringLiteral(
        "Size: <b>%1 bytes</b> | Detected: <b>%2</b> | CE Checksum: <b>%3</b><br>"
        "<small>SHA-256: %4…</small>")
        .arg(chosenInfo_.size)
        .arg(QString::fromUtf8(chosenInfo_.model_desc[0] ? chosenInfo_.model_desc : "Custom / non-Voyager 112 KB"))
        .arg(QString::fromLatin1(chosenInfo_.checksum_hex[0] ? chosenInfo_.checksum_hex : "----"))
        .arg(QString::fromLatin1(chosenInfo_.sha256_hex).left(16)));

    chkOverrideChecksum_->setVisible(false);
    if (chosenValidationRc_ == VC_FLASH_OK) {
        lblFileWarn_->setVisible(false);
        btnStartWrite_->setEnabled(true);
    } else if (chosenValidationRc_ == VC_FLASH_ERR_CHECKSUM_WARN) {
        lblFileWarn_->setText(QStringLiteral("<b>Note:</b> %1 (Allowed for custom or non-standard firmware.)").arg(QString::fromUtf8(chosenInfo_.warning_msg)));
        lblFileWarn_->setStyleSheet(QStringLiteral("QLabel { padding: 8px; border: 1px solid #c98a00; background: #fff8e1; color: #5c3d00; border-radius: 6px; }"));
        lblFileWarn_->setVisible(true);
        btnStartWrite_->setEnabled(true);
    } else {
        lblFileWarn_->setText(QStringLiteral("<b>Blocked:</b> %1").arg(QString::fromUtf8(chosenInfo_.error_msg)));
        lblFileWarn_->setStyleSheet(QStringLiteral("QLabel { padding: 8px; border: 1px solid #c62828; background: #ffebee; color: #b71c1c; border-radius: 6px; }"));
        lblFileWarn_->setVisible(true);
        btnStartWrite_->setEnabled(false);
    }
}

void FirmwareWizardDialog::appendLog(const QString &line) {
    logView_->appendPlainText(line);
}

void FirmwareWizardDialog::startReadOperation() {
    goToPage(3);
    busy_ = true;
    btnDone_->setEnabled(false);
    btnShowFile_->setVisible(false);
    btnUseFirmware_->setVisible(false);
    btnRetryBackup_->setVisible(false);
    logView_->clear();
    progress_->setValue(0);
    lblOpTitle_->setText(QStringLiteral("<b>Reading &amp; verifying firmware from calculator…</b>"));
    lblOpResult_->setText(QStringLiteral("Reading 112 KB firmware area (0x4000–0x1FFFF) twice and comparing…"));

    const QString portPath = selectedPortPath();
    const QString modelShort = selectedModelShort();
    const int expModel = selectedModel();

    auto *thread = QThread::create([this, portPath, modelShort, expModel] {
        SambaSerialPort serial;
        QString openErr;
        if (!serial.open(portPath, &openErr)) {
            QMetaObject::invokeMethod(this, [this, openErr] {
                finishOperation(false, QStringLiteral("Could not open serial port"), openErr);
            }, Qt::QueuedConnection);
            return;
        }
        vc_flash_port vt = serial.vtable();
        vc_flash_dev dev{};
        char err[384] = {0};
        if (vc_flash_connect(&vt, &dev, err, sizeof err) != VC_FLASH_OK) {
            QString msg = QString::fromUtf8(err);
            QMetaObject::invokeMethod(this, [this, msg] {
                finishOperation(false, QStringLiteral("Connection failed"), msg);
            }, Qt::QueuedConnection);
            return;
        }

        QByteArray img(VC_FLASH_IMAGE_SIZE, 0);
        auto progCb = [](void *u, int phase, uint32_t done, uint32_t total) -> int {
            auto *self = static_cast<FirmwareWizardDialog *>(u);
            int pct = 0;
            if (phase == VC_FLASH_PHASE_READ_PASS1) pct = static_cast<int>((done * 50u) / (total ? total : 1u));
            else pct = 50 + static_cast<int>((done * 50u) / (total ? total : 1u));
            QMetaObject::invokeMethod(self, [self, pct] { self->progress_->setValue(pct); }, Qt::QueuedConnection);
            return 0;
        };
        auto logCb = [](void *u, const char *line) {
            auto *self = static_cast<FirmwareWizardDialog *>(u);
            QString s = QString::fromUtf8(line);
            QMetaObject::invokeMethod(self, [self, s] { self->appendLog(s); }, Qt::QueuedConnection);
        };

        int rc = vc_flash_read_verified(&dev, reinterpret_cast<uint8_t *>(img.data()),
                                        progCb, logCb, this, err, sizeof err);
        serial.close();

        if (rc != VC_FLASH_OK) {
            QString msg = QString::fromUtf8(err);
            QMetaObject::invokeMethod(this, [this, msg] {
                finishOperation(false, QStringLiteral("Read failed"), msg);
            }, Qt::QueuedConnection);
            return;
        }

        vc_flash_image_info info{};
        vc_flash_validate_image(reinterpret_cast<const uint8_t *>(img.constData()),
                                static_cast<size_t>(img.size()), expModel, &info);
        QString cs = QString::fromLatin1(info.checksum_hex[0] ? info.checksum_hex : "0000");
        QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        QString outPath = uniqueFilePath(firmwareBackupDir(),
                                         QStringLiteral("%1-%2-%3").arg(modelShort, cs, ts),
                                         QStringLiteral(".bin"));
        QFile out(outPath);
        if (!out.open(QIODevice::WriteOnly) || out.write(img) != img.size()) {
            QString ferr = out.errorString();
            QMetaObject::invokeMethod(this, [this, ferr] {
                finishOperation(false, QStringLiteral("Could not save firmware file"), ferr);
            }, Qt::QueuedConnection);
            return;
        }
        out.flush();
        out.close();

        QString detModel = QString::fromUtf8(info.model_desc);
        QMetaObject::invokeMethod(this, [this, outPath, cs, detModel] {
            savedFilePath_ = outPath;
            btnShowFile_->setVisible(true);
            btnUseFirmware_->setVisible(true);
            finishOperation(true,
                QStringLiteral("Firmware read &amp; verified!"),
                QStringLiteral("Saved to: <code>%1</code><br>"
                               "Detected: <b>%2</b> | CE Checksum: <b>%3</b><br><br>"
                               "<b>To restart your calculator:</b> press <b>RESET</b> on the cable box, then press <b>ON</b>.")
                    .arg(outPath, detModel, cs));
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void FirmwareWizardDialog::startWriteOperation(bool restoringBackup) {
    goToPage(3);
    busy_ = true;
    writingLocked_ = true;
    btnDone_->setEnabled(false);
    btnShowFile_->setVisible(false);
    btnUseFirmware_->setVisible(false);
    btnRetryBackup_->setVisible(false);
    logView_->clear();
    progress_->setValue(0);
    lblOpTitle_->setText(restoringBackup
                             ? QStringLiteral("<b>Restoring your backup firmware…</b>")
                             : QStringLiteral("<b>Backing up, writing &amp; verifying firmware…</b>"));
    lblOpResult_->setText(QStringLiteral("Do not unplug the cable or close VoyagerCalc until finished."));

    const QString portPath = selectedPortPath();
    const QString modelShort = QStringLiteral("VoyagerCE");
    const int expModel = VC_FLASH_MODEL_ANY;
    const QByteArray imgToWrite = restoringBackup ? lastBackupData_ : chosenBinData_;
    const bool allowCsWarn = true;

    auto *thread = QThread::create([this, portPath, modelShort, expModel, imgToWrite, allowCsWarn] {
        AwakeGuard keepAwake;
        SambaSerialPort serial;
        QString openErr;
        if (!serial.open(portPath, &openErr)) {
            QMetaObject::invokeMethod(this, [this, openErr] {
                writingLocked_ = false;
                finishOperation(false, QStringLiteral("Could not open serial port"), openErr);
            }, Qt::QueuedConnection);
            return;
        }
        vc_flash_port vt = serial.vtable();
        vc_flash_dev dev{};
        char err[512] = {0};
        if (vc_flash_connect(&vt, &dev, err, sizeof err) != VC_FLASH_OK) {
            QString msg = QString::fromUtf8(err);
            QMetaObject::invokeMethod(this, [this, msg] {
                writingLocked_ = false;
                finishOperation(false, QStringLiteral("Connection failed"), msg);
            }, Qt::QueuedConnection);
            return;
        }

        struct WriteCtx {
            FirmwareWizardDialog *self;
            QString modelShort;
            QString backupPath;
        } wctx{this, modelShort, QString()};

        auto backupCb = [](void *u, const uint8_t *bkp, size_t len, const char *csHex, char *berr, size_t bcap) -> int {
            auto *wc = static_cast<WriteCtx *>(u);
            QString ts = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
            QString cs = QString::fromLatin1(csHex && csHex[0] ? csHex : "0000");
            QString path = uniqueFilePath(FirmwareWizardDialog::firmwareBackupDir(),
                                          QStringLiteral("%1-backup-%2-%3").arg(wc->modelShort, cs, ts),
                                          QStringLiteral(".bin"));
            QFile f(path);
            if (!f.open(QIODevice::WriteOnly) || f.write(reinterpret_cast<const char *>(bkp), static_cast<qint64>(len)) != static_cast<qint64>(len)) {
                QByteArray e = f.errorString().toUtf8();
                std::strncpy(berr, e.constData(), bcap - 1);
                return -1;
            }
            f.flush();
            f.close();
            wc->backupPath = path;
            QMetaObject::invokeMethod(wc->self, [s = wc->self, path] {
                s->appendLog(QStringLiteral("Mandatory backup written: %1").arg(path));
            }, Qt::QueuedConnection);
            return 0;
        };

        auto progCb = [](void *u, int phase, uint32_t done, uint32_t total) -> int {
            auto *wc = static_cast<WriteCtx *>(u);
            int pct = 0;
            uint32_t t = total ? total : 1u;
            if (phase == VC_FLASH_PHASE_BACKUP || phase == VC_FLASH_PHASE_READ_PASS1) pct = static_cast<int>((done * 10u) / t);
            else if (phase == VC_FLASH_PHASE_READ_PASS2) pct = 10 + static_cast<int>((done * 10u) / t);
            else if (phase == VC_FLASH_PHASE_WRITE) pct = 20 + static_cast<int>((done * 60u) / t);
            else if (phase == VC_FLASH_PHASE_VERIFY) pct = 80 + static_cast<int>((done * 20u) / t);
            QMetaObject::invokeMethod(wc->self, [s = wc->self, pct] { s->progress_->setValue(pct); }, Qt::QueuedConnection);
            return 0;
        };

        auto logCb = [](void *u, const char *line) {
            auto *wc = static_cast<WriteCtx *>(u);
            QString s = QString::fromUtf8(line);
            QMetaObject::invokeMethod(wc->self, [self = wc->self, s] { self->appendLog(s); }, Qt::QueuedConnection);
        };

        QByteArray bkpBuf(VC_FLASH_IMAGE_SIZE, 0);
        vc_flash_write_report rep{};
        int rc = vc_flash_write_firmware(
            &dev,
            reinterpret_cast<const uint8_t *>(imgToWrite.constData()),
            static_cast<size_t>(imgToWrite.size()),
            expModel,
            allowCsWarn ? 1 : 0,
            reinterpret_cast<uint8_t *>(bkpBuf.data()),
            backupCb, progCb, logCb, &wctx, &rep, err, sizeof err);
        serial.close();

        QString errStr = QString::fromUtf8(err);
        QString bkpPath = wctx.backupPath;
        char csOut[8] = {0};
        vc_flash_ce_checksum(reinterpret_cast<const uint8_t *>(imgToWrite.constData()),
                             static_cast<size_t>(imgToWrite.size()), nullptr, nullptr, csOut, nullptr);
        QString csStr = QString::fromLatin1(csOut);

        QMetaObject::invokeMethod(this, [this, rc, errStr, bkpPath, bkpBuf, rep, csStr] {
            writingLocked_ = false;
            if (rep.backup_taken && !bkpPath.isEmpty()) {
                lastBackupPath_ = bkpPath;
                lastBackupData_ = bkpBuf;
                lastBackupValid_ = true;
            }
            if (rc == VC_FLASH_OK) {
                savedFilePath_ = bkpPath;
                btnShowFile_->setVisible(!bkpPath.isEmpty());
                finishOperation(true,
                    QStringLiteral("Firmware written &amp; verified byte-for-byte!"),
                    QStringLiteral("Mandatory backup saved at: <code>%1</code><br><br>"
                                   "<b>Next steps on your calculator:</b><ol>"
                                   "<li>Press <b>RESET</b> on the cable box, then press <b>ON</b>.</li>"
                                   "<li><code>Pr Error</code> is normal after flashing — press any key to clear it.</li>"
                                   "<li>Verify the checksum: turn the calculator off, hold <b>g + ENTER</b>, press <b>ON</b>, then press <b>2</b>. "
                                   "It should show <b>%2</b>.</li></ol>").arg(bkpPath, csStr));
            } else {
                btnRetryBackup_->setVisible(lastBackupValid_);
                finishOperation(false,
                    QStringLiteral("Firmware write did not complete"),
                    errStr + (lastBackupValid_
                                  ? QStringLiteral("<br><br>Your pre-write backup is safe at <code>%1</code>. "
                                                   "You can click <b>Write the Backup Again</b> to restore it.")
                                        .arg(lastBackupPath_)
                                  : QString()));
            }
        }, Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void FirmwareWizardDialog::finishOperation(bool ok, const QString &headline, const QString &detail) {
    busy_ = false;
    writingLocked_ = false;
    btnDone_->setEnabled(true);
    if (ok) {
        progress_->setValue(100);
        lblOpTitle_->setText(QStringLiteral("<b style='color:#1b5e20;'>%1</b>").arg(headline));
    } else {
        lblOpTitle_->setText(QStringLiteral("<b style='color:#b71c1c;'>%1</b>").arg(headline));
    }
    lblOpResult_->setText(detail);
}

} // namespace vc
