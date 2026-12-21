// SPDX-License-Identifier: MIT
// Copyright (c) 2026 José González Divassón
#include "Modules.h"
#include "Stores.h"
#include "voyager_core.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

namespace vc {

QByteArray CalcModule::loadBaseMemory(QString *error) const {
    QFile f(memoryPath());
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not open module memory file %1: %2").arg(memoryPath(), f.errorString());
        return {};
    }
    QByteArray data = f.readAll();
    if (data.size() != VC_MEMORY_SIZE) {
        if (error) *error = QStringLiteral("Module memory file %1 is %2 bytes (expected %3).").arg(memoryFile).arg(data.size()).arg(VC_MEMORY_SIZE);
        return {};
    }
    return data;
}

bool CalcModule::hasManual() const {
    if (manualFile.isEmpty()) return false;
    return QFile::exists(manualResourcePath());
}

QString CalcModule::resolveManualPath(QString *error) const {
    if (manualFile.isEmpty()) {
        if (error) *error = QStringLiteral("This module does not include a manual.");
        return {};
    }
    const QString srcPath = manualResourcePath();
    if (!QFile::exists(srcPath)) {
        if (error) *error = QStringLiteral("Manual file “%1” was not found.").arg(manualFile);
        return {};
    }
    if (!builtIn && !srcPath.startsWith(QLatin1String(":/"))) {
        return srcPath;
    }
    QFile in(srcPath);
    if (!in.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Could not read bundled manual “%1”: %2").arg(manualFile, in.errorString());
        return {};
    }
    const QByteArray bytes = in.readAll();
    const QString dir = dataDir() + QStringLiteral("/Manuals");
    QDir().mkpath(dir);
    const QString outPath = dir + QLatin1Char('/') + manualFile;
    QFile existing(outPath);
    if (existing.exists() && existing.size() == bytes.size() && existing.open(QIODevice::ReadOnly) && existing.readAll() == bytes) {
        return outPath;
    }
    QFile out(outPath);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size()) {
        if (error) *error = QStringLiteral("Could not write manual to “%1”: %2").arg(outPath, out.errorString());
        return {};
    }
    out.close();
    return outPath;
}

QString ModuleStore::userModulesDir() {
    return dataDir() + QStringLiteral("/Modules");
}

static std::vector<int> parseAction(const QJsonValue &v) {
    std::vector<int> out;
    if (!v.isArray()) return out;
    for (const QJsonValue &elem : v.toArray()) {
        if (elem.isDouble()) {
            const int code = elem.toInt(-1);
            if (code >= 0 && code < 40) out.push_back(code);
        }
    }
    return out;
}

std::optional<CalcModule> ModuleStore::parse(const QByteArray &json, const QString &baseDir, bool builtIn, QString *error) {
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("Invalid module.json: %1").arg(pe.errorString());
        return std::nullopt;
    }
    const QJsonObject obj = doc.object();
    CalcModule m;
    m.id = obj.value(QStringLiteral("id")).toString().trimmed();
    m.name = obj.value(QStringLiteral("name")).toString().trimmed();
    m.model = obj.value(QStringLiteral("model")).toInt(15);
    m.memoryFile = obj.value(QStringLiteral("memoryFile")).toString().trimmed();
    m.manualFile = obj.value(QStringLiteral("manualFile")).toString().trimmed();
    m.overlayTitle = obj.value(QStringLiteral("overlayTitle")).toString().trimmed();
    const double blScale = obj.value(QStringLiteral("blueLabelScale")).toDouble(1.0);
    if (blScale >= 0.5 && blScale <= 2.0) m.blueLabelScale = blScale;
    m.menuLegend = obj.value(QStringLiteral("menuLegend")).toString().trimmed();
    m.baseDir = baseDir;
    m.builtIn = builtIn;

    if (m.id.isEmpty() || m.name.isEmpty() || m.memoryFile.isEmpty()) {
        if (error) *error = QStringLiteral("module.json must define id, name, and memoryFile.");
        return std::nullopt;
    }
    if (m.overlayTitle.isEmpty()) m.overlayTitle = m.name;

    const QJsonObject keysObj = obj.value(QStringLiteral("keys")).toObject();
    for (auto it = keysObj.constBegin(); it != keysObj.constEnd(); ++it) {
        bool ok = false;
        const int code = it.key().toInt(&ok);
        if (!ok || code < 0 || code >= 40 || !it.value().isObject()) continue;
        const QJsonObject ko = it.value().toObject();
        ModuleKeyOverride ov;
        ov.yellowLabel = ko.value(QStringLiteral("yellowLabel")).toString();
        ov.blueLabel = ko.value(QStringLiteral("blueLabel")).toString();
        ov.whiteLabel = ko.value(QStringLiteral("whiteLabel")).toString();
        ov.yellowAction = parseAction(ko.value(QStringLiteral("yellowAction")));
        ov.blueAction = parseAction(ko.value(QStringLiteral("blueAction")));
        if (ov.hasYellow() || ov.hasBlue() || !ov.whiteLabel.isEmpty())
            m.keys.insert(code, std::move(ov));
    }
    return m;
}

static void loadFromDir(const QString &rootDir, bool builtIn, int model, QMap<QString, CalcModule> &byId) {
    QDir root(rootDir);
    if (!root.exists()) return;
    const QStringList dirs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &sub : dirs) {
        const QString modDir = rootDir + QLatin1Char('/') + sub;
        QFile jf(modDir + QStringLiteral("/module.json"));
        if (!jf.open(QIODevice::ReadOnly)) continue;
        auto mod = ModuleStore::parse(jf.readAll(), modDir, builtIn);
        if (!mod || (model > 0 && mod->model != model)) continue;
        if (!QFile::exists(mod->memoryPath())) continue;
        byId.insert(mod->id, std::move(*mod));
    }
}

std::vector<CalcModule> ModuleStore::discover(int model) {
    QMap<QString, CalcModule> byId;
    loadFromDir(QStringLiteral(":/modules"), true, model, byId);
    loadFromDir(userModulesDir(), false, model, byId);
    std::vector<CalcModule> out;
    out.reserve(size_t(byId.size()));
    for (auto it = byId.constBegin(); it != byId.constEnd(); ++it) out.push_back(it.value());
    std::sort(out.begin(), out.end(), [](const CalcModule &a, const CalcModule &b) {
        if (a.builtIn != b.builtIn) return a.builtIn;
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

std::optional<CalcModule> ModuleStore::find(const QString &id, int model) {
    for (const CalcModule &m : discover(model))
        if (m.id == id) return m;
    return std::nullopt;
}

static QString safeId(const QString &id) {
    QString s = id;
    s.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    return s;
}

static QString moduleStatePath(const QString &firmwareId, const QString &moduleId) {
    return dataDir() + QStringLiteral("/State/module-%1-%2.vcmem").arg(firmwareId.left(16), safeId(moduleId));
}

QByteArray ModuleStateStore::load(const QString &firmwareId, const QString &moduleId) {
    if (firmwareId.isEmpty() || moduleId.isEmpty()) return {};
    QFile f(moduleStatePath(firmwareId, moduleId));
    if (!f.open(QIODevice::ReadOnly)) return {};
    QByteArray d = f.readAll();
    return d.size() == VC_MEMORY_SIZE ? d : QByteArray();
}

void ModuleStateStore::save(const QString &firmwareId, const QString &moduleId, const QByteArray &memory) {
    if (firmwareId.isEmpty() || moduleId.isEmpty() || memory.size() != VC_MEMORY_SIZE) return;
    const QString path = moduleStatePath(firmwareId, moduleId);
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(memory);
}

void ModuleStateStore::clear(const QString &firmwareId, const QString &moduleId) {
    if (firmwareId.isEmpty() || moduleId.isEmpty()) return;
    QFile::remove(moduleStatePath(firmwareId, moduleId));
}

}  // namespace vc
