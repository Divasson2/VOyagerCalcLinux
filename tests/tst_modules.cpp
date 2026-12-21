// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "CalculatorWidget.h"
#include "Inspector.h"
#include "Machine.h"
#include "MainWindow.h"
#include "Modules.h"
#include "Stores.h"
#include "TestSupport.h"
#include "voyager_core.h"
#include <QCryptographicHash>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace vc;

class ModulesTest : public QObject {
    Q_OBJECT
private slots:
    void builtInAviationPac() {
        CalculatorWidget w; // initializes Qt resources
        auto mod = ModuleStore::find(QStringLiteral("aviation-pac"), 15);
        QVERIFY(mod.has_value());
        QCOMPARE(mod->name, QStringLiteral("Aviation Pac"));
        QCOMPARE(mod->model, 15);
        QCOMPARE(mod->overlayTitle, QStringLiteral("HP15c Aviation Pac"));
        QCOMPARE(mod->blueLabelScale, 1.0);
        QCOMPARE(mod->menuLegend, QStringLiteral("Yellow: GSB A–E, GSB 0–9  ·  Blue: GSB .4–.9"));
        QVERIFY(mod->builtIn);

        QString err;
        QByteArray mem = mod->loadBaseMemory(&err);
        QVERIFY2(mem.size() == VC_MEMORY_SIZE, qPrintable(err));

        // Verify yellow (GSB A..E, 0..9) and blue (GSB .4..9) overrides
        const auto *k0 = mod->keyOverride(0);
        QVERIFY(k0 && k0->yellowLabel == QStringLiteral("Lat.Lon Load"));
        QCOMPARE(k0->yellowAction, (std::vector<int>{21, 0}));

        const auto *k7 = mod->keyOverride(6); // key '7'
        QVERIFY(k7 && k7->yellowLabel == QStringLiteral("C°→F°") && k7->blueLabel == QStringLiteral("Mach→Tas"));
        QCOMPARE(k7->yellowAction, (std::vector<int>{21, 6}));
        QCOMPARE(k7->blueAction, (std::vector<int>{21, 37, 6}));

        const auto *k1 = mod->keyOverride(26); // key '1'
        QVERIFY(k1 && k1->yellowLabel == QStringLiteral("m→ft") && k1->blueLabel.isEmpty());
        QCOMPARE(k1->yellowAction, (std::vector<int>{21, 26}));

        // Key 5 (CHS) keeps standard HP-15C MATRIX / ABS
        QVERIFY(mod->keyOverride(5) == nullptr);
    }

    void userModuleDiscoveryAndStateStore() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        qputenv("VOYAGERCALC_DATA_DIR", tmp.path().toUtf8());

        const QString customDir = ModuleStore::userModulesDir() + QStringLiteral("/custom-nav");
        QVERIFY(QDir().mkpath(customDir));
        {
            QFile jf(customDir + QStringLiteral("/module.json"));
            QVERIFY(jf.open(QIODevice::WriteOnly));
            jf.write(R"({
              "id": "custom-nav",
              "name": "Custom Nav",
              "model": 15,
              "memoryFile": "nav.vcmem",
              "overlayTitle": "HP15c Custom Nav",
              "keys": { "0": { "yellowLabel": "NAV A", "yellowAction": [21, 0] } }
            })");
        }
        {
            QFile mf(customDir + QStringLiteral("/nav.vcmem"));
            QVERIFY(mf.open(QIODevice::WriteOnly));
            mf.write(QByteArray(VC_MEMORY_SIZE, 0x42));
        }

        const auto mods = ModuleStore::discover(15);
        bool sawBuiltIn = false, sawCustom = false;
        for (const auto &m : mods) {
            if (m.id == QStringLiteral("aviation-pac")) sawBuiltIn = true;
            if (m.id == QStringLiteral("custom-nav")) sawCustom = true;
        }
        QVERIFY(sawBuiltIn);
        QVERIFY(sawCustom);

        // ModuleStateStore round-trip
        QByteArray ram(VC_MEMORY_SIZE, 0x5A);
        ModuleStateStore::save(QStringLiteral("0123456789abcdef0123456789abcdef"), QStringLiteral("aviation-pac"), ram);
        QCOMPARE(ModuleStateStore::load(QStringLiteral("0123456789abcdef0123456789abcdef"), QStringLiteral("aviation-pac")), ram);
        ModuleStateStore::clear(QStringLiteral("0123456789abcdef0123456789abcdef"), QStringLiteral("aviation-pac"));
        QVERIFY(ModuleStateStore::load(QStringLiteral("0123456789abcdef0123456789abcdef"), QStringLiteral("aviation-pac")).isEmpty());

        qunsetenv("VOYAGERCALC_DATA_DIR");
    }

    void overlayRenderingAndLegendHitTest() {
        CalculatorWidget w;
        w.setModelId(15);
        w.resize(1200, 744);
        auto mod = ModuleStore::find(QStringLiteral("aviation-pac"), 15);
        QVERIFY(mod.has_value());
        w.setModule(mod);

        // Even with Click f/g Labels OFF, clicking overridden module yellow/blue labels must still resolve to FLabel/GLabel
        w.setLegendClicks(false);
        KeyPart part = KeyPart::Face;
        const QRectF fZone7 = w.zoneRect(6, KeyPart::FLabel);
        QVERIFY(fZone7.isValid());
        QCOMPARE(w.keyAt(fZone7.center(), &part), 6);
        QCOMPARE(part, KeyPart::FLabel);

        const QRectF gZone7 = w.zoneRect(6, KeyPart::GLabel);
        QVERIFY(gZone7.isValid());
        QCOMPARE(w.keyAt(gZone7.center(), &part), 6);
        QCOMPARE(part, KeyPart::GLabel);

        // Non-overridden key (key 5 = CHS) stays Face when legendClicks is OFF
        const QRectF fZone5 = w.zoneRect(5, KeyPart::FLabel);
        QCOMPARE(w.keyAt(fZone5.center(), &part), 5);
        QCOMPARE(part, KeyPart::Face);

        // Render widget image cleanly
        QImage img(1200, 744, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        w.render(&img);
        QVERIFY(!img.isNull());

        const QByteArray previewPath = qgetenv("VC_RENDER_OVERLAY_PREVIEW");
        if (!previewPath.isEmpty()) {
            QVERIFY(img.save(QString::fromUtf8(previewPath)));
        }
    }

    void builtInFinancePacAndPreview() {
        CalculatorWidget w;
        w.setModelId(15);
        w.resize(1200, 744);
        auto mod = ModuleStore::find(QStringLiteral("finance-pac"), 15);
        QVERIFY(mod.has_value());
        QCOMPARE(mod->name, QStringLiteral("Finance Pac"));
        QCOMPARE(mod->model, 15);
        QCOMPARE(mod->overlayTitle, QStringLiteral("HP15c FINANCE"));
        QVERIFY(mod->builtIn);

        QString err;
        QByteArray mem = mod->loadBaseMemory(&err);
        QVERIFY2(mem.size() == VC_MEMORY_SIZE, qPrintable(err));

        QCOMPARE(mod->keyOverride(0)->yellowLabel, QStringLiteral("n"));
        QCOMPARE(mod->keyOverride(0)->yellowAction, (std::vector<int>{21, 0}));
        QCOMPARE(mod->blueLabelScale, 1.48);
        QCOMPARE(mod->menuLegend, QStringLiteral("Yellow: GSB A–E, GSB 0–9  ·  Blue: GSB .0–.9"));
        QCOMPARE(mod->keyOverride(6)->yellowLabel, QStringLiteral("%T"));
        QCOMPARE(mod->keyOverride(6)->yellowAction, (std::vector<int>{21, 6}));
        QCOMPARE(mod->keyOverride(7)->yellowLabel, QStringLiteral("-TAX"));
        QCOMPARE(mod->keyOverride(7)->blueLabel, QStringLiteral("+TAX"));
        QCOMPARE(mod->keyOverride(7)->blueAction, (std::vector<int>{21, 37, 7}));
        QCOMPARE(mod->keyOverride(26)->blueLabel, QStringLiteral("NPV"));
        QCOMPARE(mod->keyOverride(26)->blueAction, (std::vector<int>{21, 37, 26}));

        w.setModule(mod);
        QImage img(1200, 744, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        w.render(&img);
        QVERIFY(!img.isNull());
        const QByteArray previewPath = qgetenv("VC_RENDER_FINANCE_PREVIEW");
        if (!previewPath.isEmpty()) {
            QVERIFY(img.save(QString::fromUtf8(previewPath)));
        }
    }

    void financePacRealExecution() {
        const QByteArray fwEnv = qgetenv("VC_TEST_15C_FW");
        if (fwEnv.isEmpty() || !QFile::exists(QString::fromUtf8(fwEnv)))
            QSKIP("Set VC_TEST_15C_FW to an HP-15C CE firmware .bin to run live execution tests");

        QFile ff(QString::fromUtf8(fwEnv));
        QVERIFY(ff.open(QIODevice::ReadOnly));
        const QByteArray fw = ff.readAll();

        auto mod = ModuleStore::find(QStringLiteral("finance-pac"), 15);
        QVERIFY(mod.has_value());
        const QByteArray mem = mod->loadBaseMemory();
        QCOMPARE(mem.size(), VC_MEMORY_SIZE);

        Machine m;
        m.loadFirmware(fw);
        m.boot(nullptr);
        QCOMPARE(m.model(), 15);
        m.putMemory(mem);

        // Verify Finance Pac starts with clean stack (X, Y, Z, T) and LAST X all 0
        auto initSnap = inspect(m.calc, false);
        QVERIFY(initSnap.has_value());
        int checkedStack = 0;
        for (const auto &r : initSnap->stack) {
            if (r.name == QLatin1String("X") || r.name == QLatin1String("Y") ||
                r.name == QLatin1String("Z") || r.name == QLatin1String("T") ||
                r.name == QLatin1String("LAST X")) {
                QCOMPARE(r.raw, uint64_t(0));
                QCOMPARE(r.number, 0.0);
                ++checkedStack;
            }
        }
        QCOMPARE(checkedStack, 5);

        auto tapSeq = [&](const std::vector<int> &keys) {
            for (int k : keys) {
                m.press(k); m.run(120);
                m.release(k); m.run(250);
            }
            m.run(1500);
        };

        // 1) %T (GSB 7): 200 ENTER 50 GSB 7 => 25.0000
        tapSeq({27, 36, 36, 25, 17, 36});
        tapSeq(mod->keyOverride(6)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("25")), qPrintable(m.displayText()));

        // 2) DDAYS (GSB 9): 1.012026 ENTER 1.312026 GSB 9 => 30.0000
        tapSeq({26, 37, 36, 26, 27, 36, 27, 18, 25, 26, 37, 28, 26, 27, 36, 27, 18});
        tapSeq(mod->keyOverride(8)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("30")), qPrintable(m.displayText()));

        // 3) DATE+ (GSB .9): 1.012026 ENTER 30 GSB .9 => 1.312026
        tapSeq({26, 37, 36, 26, 27, 36, 27, 18, 25, 28, 36});
        tapSeq(mod->keyOverride(8)->blueAction);
        QVERIFY2(m.displayText().trimmed().replace(QLatin1Char(','), QLatin1Char('.')).startsWith(QStringLiteral("1.312")), qPrintable(m.displayText()));

        // 4) TVM: n=12 (GSB A), i=1 (GSB B), PV=-1000 (GSB C), FV=0 (GSB E), then PMT (GSB D then R/S) => ~88.8488
        tapSeq({26, 27}); tapSeq(mod->keyOverride(0)->yellowAction);        // 12 -> n (STO 1; R/S)
        tapSeq({26});     tapSeq(mod->keyOverride(1)->yellowAction);        // 1 -> i (STO 2; R/S)
        tapSeq({26, 36, 36, 36, 5}); tapSeq(mod->keyOverride(2)->yellowAction); // -1000 -> PV (STO 3; R/S)
        tapSeq({36});     tapSeq(mod->keyOverride(4)->yellowAction);        // 0 -> FV (STO 5; R/S)
        tapSeq(mod->keyOverride(3)->yellowAction);                          // GSB D stops at R/S
        tapSeq({20});                                                       // R/S solves PMT!
        m.run(2500);
        QVERIFY2(m.displayText().trimmed().replace(QLatin1Char(','), QLatin1Char('.')).startsWith(QStringLiteral("88.84")), qPrintable(m.displayText()));
    }

    void aviationPacRealExecution() {
        const QByteArray fwEnv = qgetenv("VC_TEST_15C_FW");
        if (fwEnv.isEmpty() || !QFile::exists(QString::fromUtf8(fwEnv)))
            QSKIP("Set VC_TEST_15C_FW to an HP-15C CE firmware .bin to run live execution tests");

        QFile ff(QString::fromUtf8(fwEnv));
        QVERIFY(ff.open(QIODevice::ReadOnly));
        const QByteArray fw = ff.readAll();

        auto mod = ModuleStore::find(QStringLiteral("aviation-pac"), 15);
        QVERIFY(mod.has_value());
        const QByteArray mem = mod->loadBaseMemory();
        QCOMPARE(mem.size(), VC_MEMORY_SIZE);

        Machine m;
        m.loadFirmware(fw);
        m.boot(nullptr);
        QCOMPARE(m.model(), 15);
        m.putMemory(mem);

        // Verify Aviation Pac v2.2 starts with clean stack (X, Y, Z, T) and LAST X all 0
        auto initSnap = inspect(m.calc, false);
        QVERIFY(initSnap.has_value());
        int checkedStack = 0;
        for (const auto &r : initSnap->stack) {
            if (r.name == QLatin1String("X") || r.name == QLatin1String("Y") ||
                r.name == QLatin1String("Z") || r.name == QLatin1String("T") ||
                r.name == QLatin1String("LAST X")) {
                QCOMPARE(r.raw, uint64_t(0));
                QCOMPARE(r.number, 0.0);
                ++checkedStack;
            }
        }
        QCOMPARE(checkedStack, 5);

        auto tapSeq = [&](const std::vector<int> &keys) {
            for (int k : keys) {
                m.press(k); m.run(120);
                m.release(k); m.run(250);
            }
            m.run(1500);
        };

        // 100 -> C°→F° (GSB 7) => 212.
        tapSeq({26, 36, 36});
        tapSeq(mod->keyOverride(6)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("212")), qPrintable(m.displayText()));

        // 212 -> F°→C° (GSB 8) => 100.
        tapSeq(mod->keyOverride(7)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("100")), qPrintable(m.displayText()));

        // 100 -> m→ft (GSB 1) => 328.1
        tapSeq({26, 36, 36});
        tapSeq(mod->keyOverride(26)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("328.1")), qPrintable(m.displayText()));

        // 1013.25 -> hPa→inHg (GSB 4) => 29.92
        tapSeq({26, 36, 26, 28, 37, 27, 17});
        tapSeq(mod->keyOverride(16)->yellowAction);
        QVERIFY2(m.displayText().trimmed().startsWith(QStringLiteral("29.92")), qPrintable(m.displayText()));
    }

    void bundledMemoryChecksums() {
        CalculatorWidget w; // initializes Qt resources
        auto av = ModuleStore::find(QStringLiteral("aviation-pac"), 15);
        auto fi = ModuleStore::find(QStringLiteral("finance-pac"), 15);
        QVERIFY(av.has_value());
        QVERIFY(fi.has_value());
        const QByteArray avMem = av->loadBaseMemory();
        const QByteArray fiMem = fi->loadBaseMemory();
        QCOMPARE(avMem.size(), VC_MEMORY_SIZE);
        QCOMPARE(fiMem.size(), VC_MEMORY_SIZE);
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(avMem, QCryptographicHash::Sha256).toHex()),
                 QStringLiteral("f0f6c899b597a65093f89c5ff74d6960d29e268863dce28dde0e79c25e8cf2e9"));
        QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(fiMem, QCryptographicHash::Sha256).toHex()),
                 QStringLiteral("352bbbb3e838ea49779c18156eefcca809282ac30d6c28f7e0aa318504393ffc"));
    }

    void pendingActionTexts() {
        PendingAction act;
        act.kind = PendingAction::ActivateModule;
        act.moduleId = QStringLiteral("aviation-pac");
        act.moduleName = QStringLiteral("Aviation Pac");
        QCOMPARE(act.title(), QStringLiteral("Load Aviation Pac?"));
        QVERIFY(act.message().contains(QStringLiteral("backup")));
        QCOMPARE(act.backupTitle(), QStringLiteral("Save Backup & Load…"));
        QCOMPARE(act.confirmTitle(), QStringLiteral("Load Without Backup"));

        PendingAction rst;
        rst.kind = PendingAction::ResetModuleMemory;
        rst.moduleId = QStringLiteral("finance-pac");
        rst.moduleName = QStringLiteral("Finance Pac");
        QCOMPARE(rst.title(), QStringLiteral("Reset Finance Pac memory?"));
        QVERIFY(rst.message().contains(QStringLiteral("fresh supplied memory")));
        QCOMPARE(rst.backupTitle(), QStringLiteral("Save Backup First…"));
        QCOMPARE(rst.confirmTitle(), QStringLiteral("Reset Module Memory"));
    }

    void moduleMemoryLifecycle() {
        QByteArray fw = vct::firmware15();
        if (fw.isEmpty()) {
            const QByteArray fwEnv = qgetenv("VC_TEST_15C_FW");
            if (!fwEnv.isEmpty() && QFile::exists(QString::fromUtf8(fwEnv))) {
                QFile ff(QString::fromUtf8(fwEnv));
                if (ff.open(QIODevice::ReadOnly)) fw = ff.readAll();
            }
        }
        if (fw.isEmpty()) QSKIP("Set VOYAGERCALC_FIRMWARE_DIR or VC_TEST_15C_FW to run MainWindow module lifecycle tests");

        QTemporaryDir dataDir, settingsDir, backupDir;
        QVERIFY(dataDir.isValid() && settingsDir.isValid() && backupDir.isValid());
        const QByteArray prevDataDir = qgetenv("VOYAGERCALC_DATA_DIR");
        qputenv("VOYAGERCALC_DATA_DIR", dataDir.path().toUtf8());
        auto restoreEnv = qScopeGuard([&] {
            if (prevDataDir.isEmpty()) qunsetenv("VOYAGERCALC_DATA_DIR");
            else qputenv("VOYAGERCALC_DATA_DIR", prevDataDir);
        });
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());

        std::vector<PendingAction> asked;
        int answer = 0;
        QString nextSave;
        QString lastSuggestedName;
        QStringList errors;

        MainWindow w;
        w.prompts.error = [&](const QString &m) { errors << m; };
        w.prompts.notice = [](const QString &) {};
        w.prompts.confirm = [&](const PendingAction &a) { asked.push_back(a); return answer; };
        w.prompts.saveFile = [&](const QString &suggested, const QString &) {
            lastSuggestedName = suggested;
            return nextSave;
        };
        w.startFirmware(fw, QStringLiteral("hp15c.bin"), false);
        QTRY_VERIFY_WITH_TIMEOUT(w.isRunning(), 10000);
        QCOMPARE(w.snapshot().model, 15);
        QVERIFY(!w.activeModule().has_value());

        const QString fwId = QString::fromLatin1(QCryptographicHash::hash(fw, QCryptographicHash::Sha256).toHex());

        // 1) Cancel on module entry -> aborts, module stays inactive
        answer = 0;
        w.activateModule(QStringLiteral("aviation-pac"));
        QCOMPARE(asked.size(), size_t(1));
        QCOMPARE(asked.back().kind, PendingAction::ActivateModule);
        QVERIFY(!w.activeModule().has_value());

        // 2) Save Backup & Load, but cancel Save dialog -> aborts, module stays inactive
        answer = 2;
        nextSave.clear();
        w.activateModule(QStringLiteral("aviation-pac"));
        QTRY_VERIFY_WITH_TIMEOUT(!lastSuggestedName.isEmpty(), 5000);
        const QString expectedPrefix = QStringLiteral("HP-15C-Backup-") + QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
        QVERIFY2(lastSuggestedName.startsWith(expectedPrefix), qPrintable(lastSuggestedName));
        QVERIFY(!w.activeModule().has_value());

        // 3) Save Backup & Load, save succeeds -> backup file written & Aviation Pac activated
        const QString backupPath = backupDir.filePath(QStringLiteral("backup.bin15c"));
        answer = 2;
        nextSave = backupPath;
        w.activateModule(QStringLiteral("aviation-pac"));
        QTRY_VERIFY_WITH_TIMEOUT(w.activeModule().has_value(), 5000);
        QCOMPARE(w.activeModule()->id, QStringLiteral("aviation-pac"));
        QVERIFY(QFile::exists(backupPath));
        QCOMPARE(QFileInfo(backupPath).size(), qint64(VC_MEMORY_SIZE));

        // 4) Modify calculator state inside Aviation Pac, then exit -> saved to ModuleStateStore
        w.press(26); QTest::qWait(60); w.release(26); QTest::qWait(60); // '1'
        w.press(27); QTest::qWait(60); w.release(27); QTest::qWait(60); // '2'
        w.press(28); QTest::qWait(60); w.release(28); QTest::qWait(60); // '3'
        w.press(25); QTest::qWait(60); w.release(25); QTest::qWait(120); // ENTER
        const QByteArray baseAv = ModuleStore::find(QStringLiteral("aviation-pac"), 15)->loadBaseMemory();
        w.deactivateModule(true);
        QVERIFY(!w.activeModule().has_value());
        const QByteArray savedAv = ModuleStateStore::load(fwId, QStringLiteral("aviation-pac"));
        QCOMPARE(savedAv.size(), VC_MEMORY_SIZE);
        QVERIFY2(savedAv != baseAv, "Modified module memory should be saved on exit");

        // 5) Re-enter Aviation Pac (Load Without Backup) -> saved per-module memory is loaded
        answer = 1;
        w.activateModule(QStringLiteral("aviation-pac"));
        QVERIFY(w.activeModule().has_value());
        QCOMPARE(w.activeModule()->id, QStringLiteral("aviation-pac"));
        QTRY_VERIFY_WITH_TIMEOUT(w.snapshot().text.contains(QStringLiteral("123")), 5000);

        // 6) Switch Aviation Pac -> Finance Pac -> Aviation Pac saved, Finance Pac activated
        answer = 1;
        w.activateModule(QStringLiteral("finance-pac"));
        QVERIFY(w.activeModule().has_value());
        QCOMPARE(w.activeModule()->id, QStringLiteral("finance-pac"));
        QVERIFY(!ModuleStateStore::load(fwId, QStringLiteral("aviation-pac")).isEmpty());
        QVERIFY(!ModuleStateStore::load(fwId, QStringLiteral("finance-pac")).isEmpty());

        // 7) Reset Module Memory -> prompts confirmation; Cancel leaves state, Confirm restores fresh bundled .vcmem
        w.press(28); QTest::qWait(60); w.release(28); QTest::qWait(60); // '3'
        w.press(25); QTest::qWait(60); w.release(25); QTest::qWait(120); // ENTER
        asked.clear();
        answer = 0;
        w.resetModuleMemory();
        QCOMPARE(asked.size(), size_t(1));
        QCOMPARE(asked.back().kind, PendingAction::ResetModuleMemory);

        answer = 1;
        w.resetModuleMemory();
        const QByteArray baseFi = ModuleStore::find(QStringLiteral("finance-pac"), 15)->loadBaseMemory();
        QCOMPARE(ModuleStateStore::load(fwId, QStringLiteral("finance-pac")), baseFi);
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join(QStringLiteral("; "))));
    }

    void bundledManuals() {
        CalculatorWidget w; // initializes Qt resources
        QTemporaryDir dataDir;
        QVERIFY(dataDir.isValid());
        const QByteArray prevDataDir = qgetenv("VOYAGERCALC_DATA_DIR");
        qputenv("VOYAGERCALC_DATA_DIR", dataDir.path().toUtf8());
        auto restoreEnv = qScopeGuard([&] {
            if (prevDataDir.isEmpty()) qunsetenv("VOYAGERCALC_DATA_DIR");
            else qputenv("VOYAGERCALC_DATA_DIR", prevDataDir);
        });

        auto av = ModuleStore::find(QStringLiteral("aviation-pac"), 15);
        auto fi = ModuleStore::find(QStringLiteral("finance-pac"), 15);
        QVERIFY(av.has_value() && fi.has_value());
        QCOMPARE(av->manualFile, QStringLiteral("aviation-pac-manual.pdf"));
        QCOMPARE(fi->manualFile, QStringLiteral("finance-pac-manual.pdf"));
        QVERIFY(av->hasManual());
        QVERIFY(fi->hasManual());

        QString err;
        const QString avPath = av->resolveManualPath(&err);
        QVERIFY2(!avPath.isEmpty(), qPrintable(err));
        QFile avf(avPath);
        QVERIFY(avf.open(QIODevice::ReadOnly));
        QByteArray avBytes = avf.readAll();
        QCOMPARE(avBytes.size(), 1157519);
        QVERIFY(avBytes.startsWith("%PDF-"));

        const QString fiPath = fi->resolveManualPath(&err);
        QVERIFY2(!fiPath.isEmpty(), qPrintable(err));
        QFile fif(fiPath);
        QVERIFY(fif.open(QIODevice::ReadOnly));
        QByteArray fiBytes = fif.readAll();
        QCOMPARE(fiBytes.size(), 904533);
        QVERIFY(fiBytes.startsWith("%PDF-"));
    }
};

QTEST_MAIN(ModulesTest)
#include "tst_modules.moc"
