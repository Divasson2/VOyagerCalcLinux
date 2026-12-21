// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
//
// Modules.h - HP-15C application modules: a keyboard overlay definition (module.json) paired
// with a 2 KB Continuous Memory file (.vcmem). Built-in modules ship in Qt resources
// (:/modules/<id>/) and user modules are discovered from <dataDir>/Modules/<folder>/.
#pragma once
#include <QByteArray>
#include <QMap>
#include <QString>
#include <optional>
#include <vector>

namespace vc {

struct ModuleKeyOverride {
    QString yellowLabel;
    QString blueLabel;
    QString whiteLabel;
    std::vector<int> yellowAction;   // key sequence to run on yellow-label click (e.g. GSB A or GSB 7)
    std::vector<int> blueAction;     // key sequence to run on blue-label click (e.g. GSB .7)
    bool hasYellow() const { return !yellowLabel.isEmpty() || !yellowAction.empty(); }
    bool hasBlue() const { return !blueLabel.isEmpty() || !blueAction.empty(); }
};

struct CalcModule {
    QString id;
    QString name;
    int model = 15;                  // 15 for HP-15C
    QString memoryFile;              // relative file name inside baseDir (e.g. "aviation-pac.vcmem")
    QString manualFile;              // optional relative PDF manual inside baseDir (e.g. "aviation-pac-manual.pdf")
    QString overlayTitle;            // printed at bottom-left of overlay (e.g. "HP15c Aviation Pac")
    double blueLabelScale = 1.0;     // optional scale multiplier for overridden blue bevel labels
    QString menuLegend;              // optional disabled legend line shown in Modules menu (e.g. GSB mapping)
    QMap<int, ModuleKeyOverride> keys;
    QString baseDir;                 // ":/modules/aviation-pac" or filesystem directory path
    bool builtIn = false;

    const ModuleKeyOverride *keyOverride(int code) const {
        auto it = keys.constFind(code);
        return it == keys.constEnd() ? nullptr : &it.value();
    }
    QString memoryPath() const { return baseDir + QLatin1Char('/') + memoryFile; }
    QString manualResourcePath() const { return manualFile.isEmpty() ? QString() : (baseDir + QLatin1Char('/') + manualFile); }
    bool hasManual() const;
    QString resolveManualPath(QString *error = nullptr) const;
    QByteArray loadBaseMemory(QString *error = nullptr) const;
};

class ModuleStore {
public:
    /// Directory where users can drop custom module folders (created on demand).
    static QString userModulesDir();
    /// Parse one module.json payload.
    static std::optional<CalcModule> parse(const QByteArray &json, const QString &baseDir, bool builtIn, QString *error = nullptr);
    /// Discover all modules for model (built-in + user folder; user folder overrides same id).
    static std::vector<CalcModule> discover(int model = 15);
    /// Find one module by id.
    static std::optional<CalcModule> find(const QString &id, int model = 15);
};

/// Per-firmware working RAM slot for each module, kept separate from the user's normal HP-15C RAM.
class ModuleStateStore {
public:
    static QByteArray load(const QString &firmwareId, const QString &moduleId);
    static void save(const QString &firmwareId, const QString &moduleId, const QByteArray &memory);
    static void clear(const QString &firmwareId, const QString &moduleId);
};

}  // namespace vc
