// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "CalculatorWidget.h"
#include "Machine.h"
#include "Modules.h"
#include "Stores.h"
#include "voyager_core.h"
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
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
};

QTEST_MAIN(ModulesTest)
#include "tst_modules.moc"
