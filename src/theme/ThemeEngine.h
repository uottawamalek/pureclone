#pragma once

#include "core/Types.h"

#include <QColor>
#include <QDBusVariant>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QFont>
#include <QObject>
#include <QPalette>
#include <QSocketNotifier>
#include <QStringList>
#include <QTimer>

#include <optional>
#include <unordered_map>

namespace pureclone {

struct ParsedThemeCandidate {
    QPalette palette;
    QString sourceName;     // "qt6ct", "kvantum", "gtk", "system"
    QString detailName;     // e.g. scheme file / theme name
    QString iconTheme;
    QString styleName;
    std::optional<QFont> appFont;
    QDateTime lastModified;
    QStringList watchedPaths;
    bool valid = false;
};

class ThemeEngine : public QObject {
    Q_OBJECT
public:
    explicit ThemeEngine(QObject* parent = nullptr);
    ~ThemeEngine() override;

    void initialize();
    void setSourcePreference(ThemeSourcePref pref);
    [[nodiscard]] ThemeSourcePref sourcePreference() const { return sourcePref_; }

    // Force immediate re-scan of all theme sources (also triggered by SIGUSR1 / IPC)
    void reloadNow();

    [[nodiscard]] const ThemePalette& palette() const { return theme_; }
    [[nodiscard]] const QPalette& qtPalette() const { return qtPalette_; }
    [[nodiscard]] QString activeSourceDescription() const;
    [[nodiscard]] QStringList watchedPaths() const;

    // Override config roots (for deterministic unit testing)
    void setCustomSearchRoots(const QString& configHome,
                              const QString& dataHome,
                              const QStringList& xdgDataDirs,
                              const QString& gtkThemeName);

    // Pure parsers (public for unit testing)
    static ParsedThemeCandidate parseQt6ct(const QString& configHome, const QString& dataHome);
    static ParsedThemeCandidate parseQt6ctColorSchemeFile(const QString& schemePath);
    static ParsedThemeCandidate parseKvantum(const QString& configHome, const QString& dataHome);
    static ParsedThemeCandidate parseKvantumThemeFile(const QString& kvconfigPath, const QString& themeName);
    static ParsedThemeCandidate parseGtkCss(const QString& configHome,
                                            const QString& dataHome,
                                            const QStringList& xdgDataDirs,
                                            const QString& gtkThemeName);
    static ParsedThemeCandidate parseGtkCssFile(const QString& cssPath, const QString& label);

    // Derive full semantic PureClone ThemePalette from any QPalette
    static ThemePalette deriveThemePalette(const QPalette& pal,
                                           const QString& sourceName,
                                           const QString& detailName,
                                           std::optional<QColor> portalAccent = std::nullopt);

    // Install SIGUSR1 handler for external theme-switch hooks
    void installSignalHandler();

    // Generate clean dynamic QSS using palette(...) tokens only (no hardcoded colors)
    static QString buildDynamicAppStyleSheet(const ThemePalette& tp);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void themeChanged(const pureclone::ThemePalette& palette);

private slots:
    void onWatchedPathChanged(const QString& path);
    void onDebouncedReload();
    void onPortalSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value);
    void onSigUsr1Activated();

private:
    void setupWatcher(const QStringList& paths);
    void connectPortalDBus();
    void queryInitialPortalSettings();
    void applyResolvedTheme(const ParsedThemeCandidate& chosen, bool isStartup);

    QFileSystemWatcher watcher_;
    QTimer debounceTimer_;
    ThemeSourcePref sourcePref_ = ThemeSourcePref::Auto;

    QPalette qtPalette_;
    ThemePalette theme_;
    bool applyingInternalPalette_ = false;
    bool initialized_ = false;

    // Optional overrides for testing
    bool useCustomRoots_ = false;
    QString customConfigHome_;
    QString customDataHome_;
    QStringList customXdgDataDirs_;
    QString customGtkTheme_;

    // Portal state
    int portalColorScheme_ = 0; // 0=no pref, 1=dark, 2=light
    std::optional<QColor> portalAccent_;

    // SIGUSR1 self-pipe
    int sigPipeFds_[2] = {-1, -1};
    QSocketNotifier* sigNotifier_ = nullptr;
};

} // namespace pureclone
