#pragma once

#include "Types.h"

#include <QKeySequence>
#include <QObject>
#include <QString>
#include <QStringList>

#include <unordered_map>

namespace pureclone {

struct AppSettings {
    int vramBudgetMB = 768;             // Adaptive GPU texture budget (128..4096 MB)
    bool showTransformHandles = true;   // Sleek on-canvas handles for laptop touchpad ergonomics
    bool showHudPills = true;           // Auto-fading corner status HUD
    bool restoreLastBoard = true;       // Re-open last board on startup
    bool autoSaveEnabled = true;        // Periodic background crash-recovery autosave
    int autoSaveIntervalSec = 45;
    bool embedImagesByDefault = true;   // False = link disk paths by default
    bool smoothAnimations = true;       // Smooth damped Space-focus & zoom transitions
    double zoomSensitivity = 1.0;
    double touchpadPanSpeed = 1.0;
    ThemeSourcePref themeSource = ThemeSourcePref::Auto;

    QString lastBoardPath;
    QStringList recentBoards;

    // Customizable action ID -> shortcut string (e.g. "pack.optimal" -> "Ctrl+Shift+P")
    std::unordered_map<QString, QString> keymap;
};

class SettingsManager : public QObject {
    Q_OBJECT
public:
    explicit SettingsManager(QObject* parent = nullptr);

    void load();
    void save() const;

    AppSettings& data() { return settings_; }
    const AppSettings& data() const { return settings_; }

    void addRecentBoard(const QString& path);
    [[nodiscard]] QKeySequence shortcutFor(const QString& actionId) const;
    void setShortcut(const QString& actionId, const QString& seq);
    void resetDefaultKeymap();

    static QString configDir();
    static QString settingsFilePath();
    static QString autoSaveFilePath();
    static std::unordered_map<QString, QString> defaultKeymap();

signals:
    void settingsChanged();

private:
    AppSettings settings_;
};

} // namespace pureclone
