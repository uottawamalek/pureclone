#include "Settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace pureclone {

SettingsManager::SettingsManager(QObject* parent) : QObject(parent) {
    settings_.keymap = defaultKeymap();
}

QString SettingsManager::configDir() {
    const QString base = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return base + QStringLiteral("/pureclone");
}

QString SettingsManager::settingsFilePath() {
    return configDir() + QStringLiteral("/config.json");
}

QString SettingsManager::autoSaveFilePath() {
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return cache + QStringLiteral("/autosave_recovery.pclone");
}

std::unordered_map<QString, QString> SettingsManager::defaultKeymap() {
    return {
        {QStringLiteral("file.new"),             QStringLiteral("Ctrl+Shift+N")},
        {QStringLiteral("file.open"),            QStringLiteral("Ctrl+O")},
        {QStringLiteral("file.import_images"),   QStringLiteral("Ctrl+I")},
        {QStringLiteral("file.save"),            QStringLiteral("Ctrl+S")},
        {QStringLiteral("file.save_as"),         QStringLiteral("Ctrl+Shift+S")},
        {QStringLiteral("file.export"),          QStringLiteral("Ctrl+E")},
        {QStringLiteral("edit.undo"),            QStringLiteral("Ctrl+Z")},
        {QStringLiteral("edit.redo"),            QStringLiteral("Ctrl+Shift+Z")},
        {QStringLiteral("edit.copy"),            QStringLiteral("Ctrl+C")},
        {QStringLiteral("edit.paste"),           QStringLiteral("Ctrl+V")},
        {QStringLiteral("edit.duplicate"),       QStringLiteral("Ctrl+D")},
        {QStringLiteral("edit.delete"),          QStringLiteral("Delete")},
        {QStringLiteral("edit.select_all"),      QStringLiteral("Ctrl+A")},
        {QStringLiteral("edit.add_note"),        QStringLiteral("Ctrl+N")},
        {QStringLiteral("edit.group"),           QStringLiteral("Ctrl+G")},
        {QStringLiteral("edit.ungroup"),         QStringLiteral("Ctrl+Shift+G")},
        {QStringLiteral("view.focus_selection"), QStringLiteral("Space")},
        {QStringLiteral("view.reset_camera"),    QStringLiteral("Ctrl+Shift+R")},
        {QStringLiteral("view.fit_all"),         QStringLiteral("F")},
        {QStringLiteral("view.flip_board"),      QStringLiteral("H")},
        {QStringLiteral("view.global_grayscale"),QStringLiteral("G")},
        {QStringLiteral("view.cycle_bg"),        QStringLiteral("B")},
        {QStringLiteral("view.cycle_grid"),      QStringLiteral("Shift+B")},
        {QStringLiteral("view.cycle_comp_grid"), QStringLiteral("Shift+G")},
        {QStringLiteral("view.toggle_handles"),  QStringLiteral("Tab")},
        {QStringLiteral("view.command_palette"), QStringLiteral("Ctrl+P")},
        {QStringLiteral("view.command_palette2"),QStringLiteral("Ctrl+K")},
        {QStringLiteral("view.fullscreen"),      QStringLiteral("F11")},
        {QStringLiteral("view.reload_theme"),    QStringLiteral("Ctrl+Shift+T")},
        {QStringLiteral("view.preferences"),     QStringLiteral("Ctrl+,")},
        {QStringLiteral("item.flip_h"),          QStringLiteral("Alt+Shift+Left")},
        {QStringLiteral("item.flip_v"),          QStringLiteral("Alt+Shift+Up")},
        {QStringLiteral("item.grayscale"),       QStringLiteral("Alt+G")},
        {QStringLiteral("item.reset_transform"), QStringLiteral("Ctrl+R")},
        {QStringLiteral("item.reset_crop"),      QStringLiteral("Ctrl+Shift+C")},
        {QStringLiteral("item.lock"),            QStringLiteral("Ctrl+L")},
        {QStringLiteral("item.bring_front"),     QStringLiteral("Up")},
        {QStringLiteral("item.send_back"),       QStringLiteral("Down")},
        {QStringLiteral("item.nearest_filter"),  QStringLiteral("P")},
        {QStringLiteral("pack.optimal"),         QStringLiteral("Ctrl+Shift+P")},
        {QStringLiteral("pack.by_name"),         QStringLiteral("Ctrl+Alt+N")},
        {QStringLiteral("pack.by_addition"),     QStringLiteral("Ctrl+Alt+A")},
        {QStringLiteral("pack.grid"),            QStringLiteral("Ctrl+Alt+G")},
        {QStringLiteral("pack.stack"),           QStringLiteral("Ctrl+Alt+S")},
        {QStringLiteral("norm.height"),          QStringLiteral("Ctrl+Alt+Up")},
        {QStringLiteral("norm.width"),           QStringLiteral("Ctrl+Alt+Right")},
        {QStringLiteral("norm.size"),            QStringLiteral("Ctrl+Alt+Home")},
        {QStringLiteral("align.left"),           QStringLiteral("Ctrl+Left")},
        {QStringLiteral("align.right"),          QStringLiteral("Ctrl+Right")},
        {QStringLiteral("align.top"),            QStringLiteral("Ctrl+Up")},
        {QStringLiteral("align.bottom"),         QStringLiteral("Ctrl+Down")},
        {QStringLiteral("tool.eyedropper"),      QStringLiteral("S")},
        {QStringLiteral("tool.pen"),             QStringLiteral("D")},
        {QStringLiteral("tool.highlighter"),     QStringLiteral("Shift+D")},
        {QStringLiteral("tool.arrow"),           QStringLiteral("A")},
        {QStringLiteral("anim.toggle_play"),     QStringLiteral("K")},
        {QStringLiteral("anim.step_next"),       QStringLiteral(".")},
        {QStringLiteral("anim.step_prev"),       QStringLiteral(",")},
    };
}

void SettingsManager::load() {
    settings_.keymap = defaultKeymap();

    QFile f(settingsFilePath());
    if (!f.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject o = doc.object();
    settings_.vramBudgetMB = std::clamp(o.value("vramBudgetMB").toInt(768), 128, 4096);
    settings_.showTransformHandles = o.value("showTransformHandles").toBool(true);
    settings_.showHudPills = o.value("showHudPills").toBool(true);
    settings_.restoreLastBoard = o.value("restoreLastBoard").toBool(true);
    settings_.autoSaveEnabled = o.value("autoSaveEnabled").toBool(true);
    settings_.autoSaveIntervalSec = std::clamp(o.value("autoSaveIntervalSec").toInt(45), 10, 600);
    settings_.embedImagesByDefault = o.value("embedImagesByDefault").toBool(true);
    settings_.smoothAnimations = o.value("smoothAnimations").toBool(true);
    settings_.zoomSensitivity = std::clamp(o.value("zoomSensitivity").toDouble(1.0), 0.25, 3.0);
    settings_.touchpadPanSpeed = std::clamp(o.value("touchpadPanSpeed").toDouble(1.0), 0.25, 3.0);
    settings_.themeSource = static_cast<ThemeSourcePref>(
        std::clamp(o.value("themeSource").toInt(0), 0, 4));
    settings_.lastBoardPath = o.value("lastBoardPath").toString();

    settings_.recentBoards.clear();
    for (const auto& v : o.value("recentBoards").toArray()) {
        const QString p = v.toString();
        if (!p.isEmpty() && QFileInfo::exists(p)) {
            settings_.recentBoards.append(p);
        }
    }

    const QJsonObject km = o.value("keymap").toObject();
    for (auto it = km.begin(); it != km.end(); ++it) {
        settings_.keymap[it.key()] = it.value().toString();
    }
}

void SettingsManager::save() const {
    QDir().mkpath(configDir());
    QJsonObject o;
    o["vramBudgetMB"] = settings_.vramBudgetMB;
    o["showTransformHandles"] = settings_.showTransformHandles;
    o["showHudPills"] = settings_.showHudPills;
    o["restoreLastBoard"] = settings_.restoreLastBoard;
    o["autoSaveEnabled"] = settings_.autoSaveEnabled;
    o["autoSaveIntervalSec"] = settings_.autoSaveIntervalSec;
    o["embedImagesByDefault"] = settings_.embedImagesByDefault;
    o["smoothAnimations"] = settings_.smoothAnimations;
    o["zoomSensitivity"] = settings_.zoomSensitivity;
    o["touchpadPanSpeed"] = settings_.touchpadPanSpeed;
    o["themeSource"] = static_cast<int>(settings_.themeSource);
    o["lastBoardPath"] = settings_.lastBoardPath;

    QJsonArray recents;
    for (const QString& p : settings_.recentBoards) {
        recents.append(p);
    }
    o["recentBoards"] = recents;

    QJsonObject km;
    for (const auto& [k, v] : settings_.keymap) {
        km[k] = v;
    }
    o["keymap"] = km;

    QFile f(settingsFilePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    }
}

void SettingsManager::addRecentBoard(const QString& path) {
    if (path.isEmpty()) return;
    const QString abs = QFileInfo(path).absoluteFilePath();
    settings_.lastBoardPath = abs;
    settings_.recentBoards.removeAll(abs);
    settings_.recentBoards.prepend(abs);
    while (settings_.recentBoards.size() > 15) {
        settings_.recentBoards.removeLast();
    }
    save();
    emit settingsChanged();
}

QKeySequence SettingsManager::shortcutFor(const QString& actionId) const {
    auto it = settings_.keymap.find(actionId);
    if (it != settings_.keymap.end()) {
        return QKeySequence(it->second);
    }
    return {};
}

void SettingsManager::setShortcut(const QString& actionId, const QString& seq) {
    settings_.keymap[actionId] = seq;
    emit settingsChanged();
}

void SettingsManager::resetDefaultKeymap() {
    settings_.keymap = defaultKeymap();
    emit settingsChanged();
}

} // namespace pureclone
