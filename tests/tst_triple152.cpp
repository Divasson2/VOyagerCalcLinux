// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
//
// HP-15C CE triple 15.2 firmware (CCCC; CBCB when the file is present). The three images
// are 15.1 / 15.2 / 15.3, each running the 15.2 program with its own memory. C9C9 stays
// 15 / 15.2 / 16. Firmware is never bundled.
#include "TestSupport.h"
#include "Emulator.h"
#include "Inspector.h"
#include "Machine.h"
#include "MainWindow.h"
#include <QAction>
#include <QElapsedTimer>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QTemporaryDir>

using namespace vc;

namespace {
template <typename F> bool waitFor(F cond, int ms = 30000) {
    QElapsedTimer t; t.start();
    while (!cond()) { if (t.elapsed() > ms) return false; QTest::qWait(10); }
    return true;
}
QByteArray firmwareCCCC() { return vct::firmwareMatching("*CCCC*.bin"); }
QByteArray firmwareCBCB() { return vct::firmwareMatching("*CBCB*.bin"); }
void type(Machine &m, const QString &keys) {
    for (const QString &k : keys.split(' ', Qt::SkipEmptyParts)) m.tap(Emulator::keyCode(m.model(), k.toLatin1().constData()));
}
}

class TstTriple152 : public QObject {
    Q_OBJECT
    QTemporaryDir data_, out_;
private slots:
    void initTestCase() {
        qputenv("VOYAGERCALC_DATA_DIR", data_.path().toUtf8());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, out_.path());
    }

    void catalogueNamesTriple152ImagesAndLeavesC9C9Alone() {
        std::map<QString, Emulator::KnownFirmware> rows;
        for (auto &k : Emulator::knownFirmwareCatalogue()) rows[k.code] = k;
        QVERIFY(rows.count("CCCC") && rows.count("CBCB") && rows.count("C9C9"));
        QCOMPARE(rows["CCCC"].variants, (std::vector<int>{151, 152, 153}));
        QCOMPARE(rows["CCCC"].modeNames(), QString("15.1 / 15.2 / 15.3"));
        QCOMPARE(rows["CCCC"].keyFor(151), 1);
        QCOMPARE(rows["CCCC"].keyFor(152), 3);
        QCOMPARE(rows["CCCC"].keyFor(153), 5);
        QVERIFY(rows["CCCC"].perModeSlots);
        QCOMPARE(rows["CBCB"].variants, (std::vector<int>{151, 152, 153}));
        QCOMPARE(rows["C9C9"].variants, (std::vector<int>{150, 152, 160}));
        QCOMPARE(rows["C9C9"].modeNames(), QString("15C / 15C (15.2) / 16C"));
        QCOMPARE(Machine::imageName(152, {151, 152, 153}), QString("15.2"));
        QCOMPARE(Machine::imageName(152, {150, 152, 160}), QString("15C (15.2)"));
        QVERIFY(!rows["CCCC"].modeNames().contains("16"));
        QVERIFY(rows["C9C9"].modeNames().contains("16C"));
    }

    void ccccLoadsSwitchesAndKeepsEachImageMemory() {
        const QByteArray fw = firmwareCCCC();
        VC_REQUIRE(fw, "CCCC triple 15.2");
        Machine m; m.loadFirmware(fw); m.boot(nullptr);
        QCOMPARE(m.calc.knownFirmware()->code, QString("CCCC"));
        QVERIFY(!m.calc.firmwareIdentification().contains("Unknown"));
        QCOMPARE(m.images(), (std::vector<int>{151, 152, 153}));
        QCOMPARE(m.variant(), 151);
        QVERIFY(m.keepsMemoryOnModelSwitch());
        QCOMPARE(m.model(), 15);
        QVERIFY(m.calc.firmwareProfileDetails().contains("15.1 / 15.2 / 15.3"));
        QVERIFY(!m.calc.firmwareProfileDetails().contains("16C:"));

        type(m, "1 1 STO 1");
        m.switchModel(152);
        QCOMPARE(m.variant(), 152);
        type(m, "2 2 STO 1");
        m.switchModel(153);
        QCOMPARE(m.variant(), 153);
        type(m, "3 3 STO 1");
        m.switchModel(151);
        QCOMPARE(m.variant(), 151);
        type(m, "RCL 1");
        QVERIFY2(m.displayText().contains("11"), qPrintable(m.displayText()));
        m.tap(Machine::keyBSP);
        m.switchModel(152);
        type(m, "RCL 1");
        QVERIFY2(m.displayText().contains("22"), qPrintable(m.displayText()));
        auto ins = inspect(m.calc, false);
        QVERIFY(ins && ins->pool);
        QCOMPARE(ins->pool->variant, 152);
        QCOMPARE(ins->variant, 152);
    }

    void ccccModelMenuUsesTripleNamesAndReportsASuccessfulSwitch() {
        const QByteArray fw = firmwareCCCC();
        VC_REQUIRE(fw, "CCCC triple 15.2");
        MainWindow w;
        w.prompts.confirm = [](const PendingAction &a) {
            if (a.kind == PendingAction::SwitchModel) {
                const QString title = a.title();
                if (!title.contains(Machine::imageName(a.variant, a.images))) return 0;
            }
            return 1;
        };
        QStringList errors;
        w.prompts.error = [&](const QString &e) { errors << e; };
        w.startFirmware(fw, QStringLiteral("CCCC"), false);
        QVERIFY(waitFor([&] { return w.isRunning(); }));
        QCOMPARE(w.snapshot().variant, 151);

        QStringList labels;
        for (QAction *a : w.menuBar()->actions()) {
            if (a->text() != QLatin1String("Model") || !a->menu()) continue;
            for (QAction *item : a->menu()->actions())
                if (item->isCheckable()) labels << item->text();
        }
        QCOMPARE(labels, (QStringList{"15.1", "15.2", "15.3"}));

        w.chooseModel(152);
        QVERIFY(waitFor([&] { return !w.isSwitching() && w.snapshot().variant == 152; }));
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join('\n')));
        w.chooseModel(153);
        QVERIFY(waitFor([&] { return !w.isSwitching() && w.snapshot().variant == 153; }));
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join('\n')));
        w.chooseModel(151);
        QVERIFY(waitFor([&] { return !w.isSwitching() && w.snapshot().variant == 151; }));
        QVERIFY2(errors.isEmpty(), qPrintable(errors.join('\n')));
    }

    void cbcbIsRecognisedWhenPresent() {
        const QByteArray fw = firmwareCBCB();
        if (fw.isEmpty()) QSKIP("no CBCB firmware");
        Machine m; m.loadFirmware(fw); m.boot(nullptr);
        QCOMPARE(m.calc.knownFirmware()->code, QString("CBCB"));
        QCOMPARE(m.images(), (std::vector<int>{151, 152, 153}));
        QCOMPARE(m.variant(), 151);
        m.switchModel(153);
        QCOMPARE(m.variant(), 153);
    }
};

QTEST_MAIN(TstTriple152)
#include "tst_triple152.moc"
