#include "ThemeEngine.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QTextStream>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <unistd.h>
#include <unordered_set>

namespace pureclone {

namespace {

int gSigUsr1WriteFd = -1;

void posixSigUsr1Handler(int) {
    if (gSigUsr1WriteFd >= 0) {
        const char b = 1;
        [[maybe_unused]] const ssize_t r = ::write(gSigUsr1WriteFd, &b, 1);
    }
}

QString expandUserPath(QString p) {
    p = p.trimmed();
    if (p.startsWith(QStringLiteral("~/"))) {
        p = QDir::homePath() + p.mid(1);
    }
    p.replace(QStringLiteral("$HOME"), QDir::homePath());
    return p;
}

double relativeLuminance(const QColor& c) {
    auto lin = [](double v) {
        return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
}

QColor blendColors(const QColor& a, const QColor& b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return QColor::fromRgbF(
        static_cast<float>(a.redF() * (1.0 - t) + b.redF() * t),
        static_cast<float>(a.greenF() * (1.0 - t) + b.greenF() * t),
        static_cast<float>(a.blueF() * (1.0 - t) + b.blueF() * t),
        static_cast<float>(a.alphaF() * (1.0 - t) + b.alphaF() * t)
    );
}

QColor withAlpha(QColor c, int alpha) {
    c.setAlpha(std::clamp(alpha, 0, 255));
    return c;
}

// Parse a comma-separated list of qt6ct colors into a QPalette ColorGroup
void applyQt6ctGroup(QPalette& pal, QPalette::ColorGroup group, const QStringList& rawColors) {
    if (rawColors.size() < 17) return;

    auto parseColor = [](const QString& s) -> QColor {
        QString t = s.trimmed();
        if (t.startsWith('"') && t.endsWith('"')) t = t.mid(1, t.size() - 2);
        return QColor(t);
    };

    const int n = static_cast<int>(rawColors.size());
    if (n >= 22) {
        for (int i = 0; i < 22 && i < QPalette::NColorRoles; ++i) {
            const QColor c = parseColor(rawColors[i]);
            if (c.isValid()) {
                pal.setColor(group, static_cast<QPalette::ColorRole>(i), c);
            }
        }
        return;
    }

    // Standard qt6ct / qt5ct layout skips QPalette::NoRole (17):
    // 0..16 -> roles 0..16, 17 -> ToolTipBase(18), 18 -> ToolTipText(19),
    // 19 -> PlaceholderText(20), 20 -> Accent(21)
    static constexpr QPalette::ColorRole kQt6ctRoles[] = {
        QPalette::WindowText,      // 0
        QPalette::Button,          // 1
        QPalette::Light,           // 2
        QPalette::Midlight,        // 3
        QPalette::Dark,            // 4
        QPalette::Mid,             // 5
        QPalette::Text,            // 6
        QPalette::BrightText,      // 7
        QPalette::ButtonText,      // 8
        QPalette::Base,            // 9
        QPalette::Window,          // 10
        QPalette::Shadow,          // 11
        QPalette::Highlight,       // 12
        QPalette::HighlightedText, // 13
        QPalette::Link,            // 14
        QPalette::LinkVisited,     // 15
        QPalette::AlternateBase,   // 16
        QPalette::ToolTipBase,     // 17 -> role 18
        QPalette::ToolTipText,     // 18 -> role 19
        QPalette::PlaceholderText, // 19 -> role 20
        QPalette::Accent,          // 20 -> role 21
    };

    const int limit = std::min<int>(n, static_cast<int>(std::size(kQt6ctRoles)));
    for (int i = 0; i < limit; ++i) {
        const QColor c = parseColor(rawColors[i]);
        if (c.isValid()) {
            pal.setColor(group, kQt6ctRoles[i], c);
        }
    }
    if (limit <= 20) {
        pal.setColor(group, QPalette::Accent, pal.color(group, QPalette::Highlight));
    }
}

// Parse INI-style files cleanly without QSettings' backslash/comma quirks
std::unordered_map<QString, std::unordered_map<QString, QString>> parseSimpleIni(const QString& path) {
    std::unordered_map<QString, std::unordered_map<QString, QString>> sections;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return sections;
    }
    QString currentSection;
    QTextStream ts(&f);
    while (!ts.atEnd()) {
        QString line = ts.readLine().trimmed();
        if (line.isEmpty() || line.startsWith('#') || line.startsWith(';')) continue;
        if (line.startsWith('[') && line.endsWith(']')) {
            currentSection = line.mid(1, line.size() - 2).trimmed();
            continue;
        }
        const qsizetype eq = line.indexOf('=');
        if (eq > 0) {
            QString key = line.left(eq).trimmed();
            QString val = line.mid(eq + 1).trimmed();
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.mid(1, val.size() - 2);
            }
            sections[currentSection][key] = val;
        }
    }
    return sections;
}

// --- GTK CSS @define-color parser with @import, rgb/rgba, alpha, mix, shade ---

QString stripCssComments(const QString& css) {
    QString out;
    out.reserve(css.size());
    bool inComment = false;
    for (qsizetype i = 0; i < css.size(); ++i) {
        if (!inComment && i + 1 < css.size() && css[i] == '/' && css[i + 1] == '*') {
            inComment = true;
            ++i;
            continue;
        }
        if (inComment && i + 1 < css.size() && css[i] == '*' && css[i + 1] == '/') {
            inComment = false;
            ++i;
            continue;
        }
        if (!inComment) {
            out.append(css[i]);
        }
    }
    return out;
}

void collectGtkCssDefines(const QString& filePath,
                          std::unordered_map<QString, QString>& rawDefs,
                          QStringList& visitedFiles,
                          QDateTime& latestMtime,
                          int depth = 0) {
    if (depth > 6) return;
    QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) return;
    const QString canonical = fi.canonicalFilePath();
    if (visitedFiles.contains(canonical)) return;
    visitedFiles.append(canonical);
    if (!visitedFiles.contains(filePath)) visitedFiles.append(filePath);
    if (fi.lastModified() > latestMtime) {
        latestMtime = fi.lastModified();
    }

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
    const QString content = stripCssComments(QString::fromUtf8(f.readAll()));
    const QDir baseDir = fi.absoluteDir();

    // Handle @import url("...") and @import "..."
    static const QRegularExpression importRe(
        QStringLiteral(R"(@import\s+(?:url\s*\(\s*)?["']?([^"')\s;]+)["']?\s*\)?\s*;)"));
    auto impIt = importRe.globalMatch(content);
    while (impIt.hasNext()) {
        const auto m = impIt.next();
        QString target = m.captured(1).trimmed();
        if (target.startsWith(QStringLiteral("file://"))) {
            target = target.mid(7);
        }
        if (target.startsWith(QStringLiteral("resource://"))) {
            continue;
        }
        QString resolved = QFileInfo(target).isAbsolute() ? target : baseDir.filePath(target);
        collectGtkCssDefines(resolved, rawDefs, visitedFiles, latestMtime, depth + 1);
    }

    // Handle @define-color name value;
    static const QRegularExpression defineRe(
        QStringLiteral(R"(@define-color\s+([A-Za-z0-9_-]+)\s+([^;]+);)"));
    auto defIt = defineRe.globalMatch(content);
    while (defIt.hasNext()) {
        const auto m = defIt.next();
        rawDefs[m.captured(1).trimmed()] = m.captured(2).trimmed();
    }
}

QStringList splitTopLevelArgs(const QString& argsStr) {
    QStringList parts;
    int depth = 0;
    qsizetype start = 0;
    for (qsizetype i = 0; i < argsStr.size(); ++i) {
        const QChar ch = argsStr[i];
        if (ch == '(') ++depth;
        else if (ch == ')') --depth;
        else if (ch == ',' && depth == 0) {
            parts.append(argsStr.mid(start, i - start).trimmed());
            start = i + 1;
        }
    }
    if (start < argsStr.size()) {
        parts.append(argsStr.mid(start).trimmed());
    }
    return parts;
}

QColor evalGtkColorExpr(const QString& exprRaw,
                        const std::unordered_map<QString, QString>& defs,
                        int depth = 0) {
    if (depth > 12) return {};
    const QString expr = exprRaw.trimmed();
    if (expr.isEmpty()) return {};

    if (expr.startsWith('@')) {
        const QString name = expr.mid(1).trimmed();
        auto it = defs.find(name);
        if (it != defs.end()) {
            return evalGtkColorExpr(it->second, defs, depth + 1);
        }
        return {};
    }

    if (expr.startsWith('#')) {
        // CSS 8-digit hex is #RRGGBBAA whereas Qt QColor is #AARRGGBB!
        if (expr.size() == 9) {
            bool ok = false;
            const uint32_t rgba = expr.mid(1).toUInt(&ok, 16);
            if (ok) {
                return QColor((rgba >> 24) & 0xFF, (rgba >> 16) & 0xFF,
                              (rgba >> 8) & 0xFF, rgba & 0xFF);
            }
        }
        QColor c(expr);
        if (c.isValid()) return c;
    }

    auto parseChan = [](const QString& s) -> int {
        QString t = s.trimmed();
        if (t.endsWith('%')) {
            return std::clamp(static_cast<int>(std::round(t.chopped(1).toDouble() * 2.55)), 0, 255);
        }
        return std::clamp(static_cast<int>(std::round(t.toDouble())), 0, 255);
    };

    const qsizetype openParen = expr.indexOf('(');
    if (openParen > 0 && expr.endsWith(')')) {
        const QString fn = expr.left(openParen).trimmed().toLower();
        const QString inner = expr.mid(openParen + 1, expr.size() - openParen - 2);
        const QStringList args = splitTopLevelArgs(inner);

        if (fn == QStringLiteral("rgb") && args.size() == 3) {
            return QColor(parseChan(args[0]), parseChan(args[1]), parseChan(args[2]));
        }
        if (fn == QStringLiteral("rgba") && args.size() == 4) {
            double a = args[3].toDouble();
            if (args[3].endsWith('%')) a = args[3].chopped(1).toDouble() / 100.0;
            return QColor(parseChan(args[0]), parseChan(args[1]), parseChan(args[2]),
                          std::clamp(static_cast<int>(std::round(a * 255.0)), 0, 255));
        }
        if (fn == QStringLiteral("alpha") && args.size() == 2) {
            QColor base = evalGtkColorExpr(args[0], defs, depth + 1);
            if (base.isValid()) {
                const double factor = std::clamp(args[1].toDouble(), 0.0, 1.0);
                base.setAlphaF(static_cast<float>(std::clamp(base.alphaF() * factor, 0.0, 1.0)));
                return base;
            }
        }
        if (fn == QStringLiteral("mix") && args.size() == 3) {
            const QColor c1 = evalGtkColorExpr(args[0], defs, depth + 1);
            const QColor c2 = evalGtkColorExpr(args[1], defs, depth + 1);
            if (c1.isValid() && c2.isValid()) {
                return blendColors(c1, c2, args[2].toDouble());
            }
        }
        if (fn == QStringLiteral("shade") && args.size() == 2) {
            const QColor c = evalGtkColorExpr(args[0], defs, depth + 1);
            if (c.isValid()) {
                const double f = std::clamp(args[1].toDouble(), 0.05, 3.0);
                return QColor::fromRgbF(
                    static_cast<float>(std::clamp(c.redF() * f, 0.0, 1.0)),
                    static_cast<float>(std::clamp(c.greenF() * f, 0.0, 1.0)),
                    static_cast<float>(std::clamp(c.blueF() * f, 0.0, 1.0)),
                    c.alphaF());
            }
        }
        if (fn == QStringLiteral("lighter") && args.size() == 1) {
            const QColor c = evalGtkColorExpr(args[0], defs, depth + 1);
            if (c.isValid()) return c.lighter(120);
        }
        if (fn == QStringLiteral("darker") && args.size() == 1) {
            const QColor c = evalGtkColorExpr(args[0], defs, depth + 1);
            if (c.isValid()) return c.darker(120);
        }
    }

    QColor named(expr);
    return named.isValid() ? named : QColor();
}

QPalette buildPaletteFromBaseColors(const QColor& windowBg,
                                    const QColor& baseBg,
                                    const QColor& altBaseBg,
                                    const QColor& buttonBg,
                                    const QColor& textFg,
                                    const QColor& windowFg,
                                    const QColor& accentBg,
                                    const QColor& accentFg,
                                    const QColor& borderCol) {
    QPalette pal;
    const bool dark = relativeLuminance(windowBg) < 0.42;
    const QColor disabledText = blendColors(textFg, windowBg, 0.52);
    const QColor placeholder = blendColors(textFg, baseBg, 0.48);
    const QColor light = dark ? buttonBg.lighter(135) : buttonBg.lighter(115);
    const QColor midlight = blendColors(buttonBg, light, 0.5);
    const QColor darkCol = dark ? windowBg.darker(145) : borderCol.darker(115);
    const QColor mid = borderCol.isValid() ? borderCol : blendColors(buttonBg, darkCol, 0.5);
    const QColor tooltipBg = dark ? baseBg.lighter(118) : baseBg.darker(104);

    auto fillGroup = [&](QPalette::ColorGroup grp, const QColor& fg, const QColor& hl) {
        pal.setColor(grp, QPalette::Window, windowBg);
        pal.setColor(grp, QPalette::WindowText, fg);
        pal.setColor(grp, QPalette::Base, baseBg);
        pal.setColor(grp, QPalette::AlternateBase, altBaseBg);
        pal.setColor(grp, QPalette::Button, buttonBg);
        pal.setColor(grp, QPalette::ButtonText, fg);
        pal.setColor(grp, QPalette::Text, fg);
        pal.setColor(grp, QPalette::BrightText, dark ? QColor(255, 255, 255) : QColor(0, 0, 0));
        pal.setColor(grp, QPalette::Light, light);
        pal.setColor(grp, QPalette::Midlight, midlight);
        pal.setColor(grp, QPalette::Mid, mid);
        pal.setColor(grp, QPalette::Dark, darkCol);
        pal.setColor(grp, QPalette::Shadow, QColor(0, 0, 0, 160));
        pal.setColor(grp, QPalette::Highlight, hl);
        pal.setColor(grp, QPalette::HighlightedText, accentFg);
        pal.setColor(grp, QPalette::Accent, hl);
        pal.setColor(grp, QPalette::Link, accentBg);
        pal.setColor(grp, QPalette::LinkVisited, accentBg.darker(115));
        pal.setColor(grp, QPalette::ToolTipBase, tooltipBg);
        pal.setColor(grp, QPalette::ToolTipText, fg);
        pal.setColor(grp, QPalette::PlaceholderText, placeholder);
    };

    fillGroup(QPalette::Active, textFg, accentBg);
    fillGroup(QPalette::Inactive, windowFg, blendColors(accentBg, windowBg, 0.25));
    fillGroup(QPalette::Disabled, disabledText, blendColors(accentBg, windowBg, 0.5));
    return pal;
}

} // namespace

ThemeEngine::ThemeEngine(QObject* parent) : QObject(parent) {
    debounceTimer_.setSingleShot(true);
    debounceTimer_.setInterval(65);
    connect(&debounceTimer_, &QTimer::timeout, this, &ThemeEngine::onDebouncedReload);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, &ThemeEngine::onWatchedPathChanged);
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, &ThemeEngine::onWatchedPathChanged);
}

ThemeEngine::~ThemeEngine() {
    if (gSigUsr1WriteFd == sigPipeFds_[1]) {
        gSigUsr1WriteFd = -1;
    }
    if (sigPipeFds_[0] >= 0) ::close(sigPipeFds_[0]);
    if (sigPipeFds_[1] >= 0) ::close(sigPipeFds_[1]);
}

void ThemeEngine::setCustomSearchRoots(const QString& configHome,
                                       const QString& dataHome,
                                       const QStringList& xdgDataDirs,
                                       const QString& gtkThemeName) {
    useCustomRoots_ = true;
    customConfigHome_ = configHome;
    customDataHome_ = dataHome;
    customXdgDataDirs_ = xdgDataDirs;
    customGtkTheme_ = gtkThemeName;
}

void ThemeEngine::initialize() {
    if (initialized_) return;
    initialized_ = true;

    if (qApp) {
        if (auto* hints = QGuiApplication::styleHints()) {
            connect(hints, &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
                if (!applyingInternalPalette_) {
                    debounceTimer_.start();
                }
            });
        }
        qApp->installEventFilter(this);
    }

    connectPortalDBus();
    queryInitialPortalSettings();
    reloadNow();
}

void ThemeEngine::installSignalHandler() {
    if (sigPipeFds_[0] >= 0) return;
    if (::pipe(sigPipeFds_) != 0) return;

    gSigUsr1WriteFd = sigPipeFds_[1];
    sigNotifier_ = new QSocketNotifier(sigPipeFds_[0], QSocketNotifier::Read, this);
    connect(sigNotifier_, &QSocketNotifier::activated, this, &ThemeEngine::onSigUsr1Activated);

    struct sigaction sa {};
    sa.sa_handler = posixSigUsr1Handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    ::sigaction(SIGUSR1, &sa, nullptr);
}

void ThemeEngine::onSigUsr1Activated() {
    char buf[64];
    [[maybe_unused]] const ssize_t n = ::read(sigPipeFds_[0], buf, sizeof(buf));
    reloadNow();
}

void ThemeEngine::setSourcePreference(ThemeSourcePref pref) {
    if (sourcePref_ != pref) {
        sourcePref_ = pref;
        reloadNow();
    }
}

void ThemeEngine::connectPortalDBus() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                QStringLiteral("/org/freedesktop/portal/desktop"),
                QStringLiteral("org.freedesktop.portal.Settings"),
                QStringLiteral("SettingChanged"),
                this,
                SLOT(onPortalSettingChanged(QString,QString,QDBusVariant)));
}

void ThemeEngine::queryInitialPortalSettings() {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) return;
    QDBusInterface iface(QStringLiteral("org.freedesktop.portal.Desktop"),
                         QStringLiteral("/org/freedesktop/portal/desktop"),
                         QStringLiteral("org.freedesktop.portal.Settings"),
                         bus);
    if (!iface.isValid()) return;

    QDBusReply<QDBusVariant> csReply = iface.call(
        QStringLiteral("Read"),
        QStringLiteral("org.freedesktop.appearance"),
        QStringLiteral("color-scheme"));
    if (csReply.isValid()) {
        QVariant inner = csReply.value().variant();
        if (inner.canConvert<QDBusVariant>()) {
            inner = inner.value<QDBusVariant>().variant();
        }
        portalColorScheme_ = inner.toInt();
    }
}

void ThemeEngine::onPortalSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value) {
    if (ns != QStringLiteral("org.freedesktop.appearance")) return;
    if (key == QStringLiteral("color-scheme")) {
        portalColorScheme_ = value.variant().toInt();
        debounceTimer_.start();
    } else if (key == QStringLiteral("accent-color")) {
        // Portal returns (ddd) RGB floats in [0, 1]
        const QVariant v = value.variant();
        if (v.canConvert<QVariantList>()) {
            const auto list = v.toList();
            if (list.size() >= 3) {
                portalAccent_ = QColor::fromRgbF(
                    static_cast<float>(std::clamp(list[0].toDouble(), 0.0, 1.0)),
                    static_cast<float>(std::clamp(list[1].toDouble(), 0.0, 1.0)),
                    static_cast<float>(std::clamp(list[2].toDouble(), 0.0, 1.0)));
                debounceTimer_.start();
            }
        }
    }
}

void ThemeEngine::onWatchedPathChanged(const QString&) {
    debounceTimer_.start();
}

void ThemeEngine::onDebouncedReload() {
    reloadNow();
}

ParsedThemeCandidate ThemeEngine::parseQt6ctColorSchemeFile(const QString& schemePath) {
    ParsedThemeCandidate out;
    QFileInfo fi(schemePath);
    if (!fi.exists() || !fi.isFile()) return out;

    const auto ini = parseSimpleIni(schemePath);
    auto secIt = ini.find(QStringLiteral("ColorScheme"));
    if (secIt == ini.end()) return out;

    const auto& kv = secIt->second;
    auto actIt = kv.find(QStringLiteral("active_colors"));
    if (actIt == kv.end() || actIt->second.isEmpty()) return out;

    QPalette pal = qApp ? qApp->palette() : QPalette();
    applyQt6ctGroup(pal, QPalette::Active, actIt->second.split(',', Qt::SkipEmptyParts));

    if (auto inIt = kv.find(QStringLiteral("inactive_colors")); inIt != kv.end()) {
        applyQt6ctGroup(pal, QPalette::Inactive, inIt->second.split(',', Qt::SkipEmptyParts));
    }
    if (auto disIt = kv.find(QStringLiteral("disabled_colors")); disIt != kv.end()) {
        applyQt6ctGroup(pal, QPalette::Disabled, disIt->second.split(',', Qt::SkipEmptyParts));
    }

    out.palette = pal;
    out.sourceName = QStringLiteral("qt6ct");
    out.detailName = fi.completeBaseName();
    out.lastModified = fi.lastModified();
    out.watchedPaths << schemePath << fi.canonicalFilePath() << fi.absolutePath();
    out.valid = true;
    return out;
}

ParsedThemeCandidate ThemeEngine::parseQt6ct(const QString& configHome, const QString& dataHome) {
    ParsedThemeCandidate out;
    const QString confPath = configHome + QStringLiteral("/qt6ct/qt6ct.conf");
    QFileInfo confFi(confPath);
    out.watchedPaths << (configHome + QStringLiteral("/qt6ct")) << confPath;

    if (!confFi.exists()) {
        return out;
    }
    out.watchedPaths << confFi.canonicalFilePath();

    const auto ini = parseSimpleIni(confPath);
    const auto appSecIt = ini.find(QStringLiteral("Appearance"));
    if (appSecIt == ini.end()) {
        return out;
    }
    const auto& app = appSecIt->second;

    auto getVal = [&](const QString& k) -> QString {
        auto it = app.find(k);
        return (it != app.end()) ? it->second : QString();
    };

    const bool customPalette = (getVal(QStringLiteral("custom_palette")).toLower() == QStringLiteral("true"));
    const QString style = getVal(QStringLiteral("style"));
    const QString iconTheme = getVal(QStringLiteral("icon_theme"));
    QString schemePath = expandUserPath(getVal(QStringLiteral("color_scheme_path")));

    std::optional<QFont> appFont;
    if (auto fSec = ini.find(QStringLiteral("Fonts")); fSec != ini.end()) {
        auto gIt = fSec->second.find(QStringLiteral("general"));
        if (gIt != fSec->second.end() && !gIt->second.isEmpty()) {
            QFont f;
            if (f.fromString(gIt->second)) {
                appFont = f;
            }
        }
    }

    if (customPalette && !schemePath.isEmpty()) {
        if (!QFileInfo::exists(schemePath)) {
            const QStringList searchDirs{
                configHome + QStringLiteral("/qt6ct/colors"),
                dataHome + QStringLiteral("/qt6ct/colors"),
                QStringLiteral("/usr/share/qt6ct/colors"),
                QStringLiteral("/usr/local/share/qt6ct/colors"),
            };
            for (const QString& d : searchDirs) {
                const QString cand = d + QStringLiteral("/") + QFileInfo(schemePath).fileName();
                if (QFileInfo::exists(cand)) {
                    schemePath = cand;
                    break;
                }
            }
        }
        out = parseQt6ctColorSchemeFile(schemePath);
        out.watchedPaths << confPath << confFi.canonicalFilePath() << (configHome + QStringLiteral("/qt6ct"));
        if (out.valid) {
            out.styleName = style;
            out.iconTheme = iconTheme;
            out.appFont = appFont;
            if (confFi.lastModified() > out.lastModified) {
                out.lastModified = confFi.lastModified();
            }
            return out;
        }
    }

    // Even without custom_palette, return metadata (style/icons/font) for Kvantum coordination
    out.styleName = style;
    out.iconTheme = iconTheme;
    out.appFont = appFont;
    out.lastModified = confFi.lastModified();
    return out;
}

ParsedThemeCandidate ThemeEngine::parseKvantumThemeFile(const QString& kvconfigPath, const QString& themeName) {
    ParsedThemeCandidate out;
    QFileInfo fi(kvconfigPath);
    if (!fi.exists() || !fi.isFile()) return out;

    const auto ini = parseSimpleIni(kvconfigPath);
    auto secIt = ini.find(QStringLiteral("GeneralColors"));
    if (secIt == ini.end()) return out;
    const auto& kv = secIt->second;

    auto col = [&](const QString& key, const QColor& fallback) -> QColor {
        auto it = kv.find(key);
        if (it != kv.end()) {
            QColor c(it->second.trimmed());
            if (c.isValid()) return c;
        }
        return fallback;
    };

    const QColor windowBg = col(QStringLiteral("window.color"), QColor());
    const QColor baseBg = col(QStringLiteral("base.color"), windowBg);
    const QColor textFg = col(QStringLiteral("text.color"), col(QStringLiteral("window.text.color"), QColor()));
    if (!windowBg.isValid() || !textFg.isValid()) return out;

    const bool dark = relativeLuminance(windowBg) < 0.42;
    const QColor altBase = col(QStringLiteral("alt.base.color"),
                               dark ? baseBg.lighter(110) : baseBg.darker(104));
    const QColor buttonBg = col(QStringLiteral("button.color"),
                                dark ? windowBg.lighter(115) : windowBg.darker(106));
    const QColor windowFg = col(QStringLiteral("window.text.color"), textFg);
    const QColor highlight = col(QStringLiteral("highlight.color"), QColor(122, 162, 247));
    const QColor hlText = col(QStringLiteral("highlight.text.color"),
                              relativeLuminance(highlight) < 0.45 ? QColor(255, 255, 255) : QColor(20, 20, 24));
    const QColor midCol = col(QStringLiteral("mid.color"), blendColors(windowBg, textFg, 0.22));

    out.palette = buildPaletteFromBaseColors(
        windowBg, baseBg, altBase, buttonBg, textFg, windowFg, highlight, hlText, midCol);
    if (auto lnk = col(QStringLiteral("link.color"), QColor()); lnk.isValid()) {
        out.palette.setColor(QPalette::Link, lnk);
    }
    out.sourceName = QStringLiteral("kvantum");
    out.detailName = themeName.isEmpty() ? fi.completeBaseName() : themeName;
    out.styleName = QStringLiteral("kvantum");
    out.lastModified = fi.lastModified();
    out.watchedPaths << kvconfigPath << fi.canonicalFilePath() << fi.absolutePath();
    out.valid = true;
    return out;
}

ParsedThemeCandidate ThemeEngine::parseKvantum(const QString& configHome, const QString& dataHome) {
    ParsedThemeCandidate out;
    const QString kvDir = configHome + QStringLiteral("/Kvantum");
    const QString mainConf = kvDir + QStringLiteral("/kvantum.kvconfig");
    out.watchedPaths << kvDir << mainConf;

    QFileInfo mainFi(mainConf);
    if (!mainFi.exists()) return out;
    out.watchedPaths << mainFi.canonicalFilePath();

    const auto ini = parseSimpleIni(mainConf);
    auto genIt = ini.find(QStringLiteral("General"));
    if (genIt == ini.end()) return out;
    auto thIt = genIt->second.find(QStringLiteral("theme"));
    if (thIt == genIt->second.end() || thIt->second.isEmpty()) return out;

    QString themeName = thIt->second.trimmed();
    QString cleanName = themeName;
    if (cleanName.endsWith('#')) cleanName.chop(1);

    const QStringList searchBases{
        kvDir,
        dataHome + QStringLiteral("/Kvantum"),
        QStringLiteral("/usr/share/Kvantum"),
        QStringLiteral("/usr/local/share/Kvantum"),
    };

    for (const QString& base : searchBases) {
        for (const QString& name : {themeName, cleanName}) {
            const QString cand = base + QStringLiteral("/") + name + QStringLiteral("/") + name + QStringLiteral(".kvconfig");
            if (QFileInfo::exists(cand)) {
                out = parseKvantumThemeFile(cand, themeName);
                out.watchedPaths << kvDir << mainConf << mainFi.canonicalFilePath();
                if (mainFi.lastModified() > out.lastModified) {
                    out.lastModified = mainFi.lastModified();
                }
                return out;
            }
        }
    }
    return out;
}

ParsedThemeCandidate ThemeEngine::parseGtkCssFile(const QString& cssPath, const QString& label) {
    ParsedThemeCandidate out;
    std::unordered_map<QString, QString> defs;
    QStringList visited;
    QDateTime latest;
    collectGtkCssDefines(cssPath, defs, visited, latest);
    if (defs.empty()) {
        return out;
    }

    auto pick = [&](std::initializer_list<const char*> names) -> QColor {
        for (const char* n : names) {
            auto it = defs.find(QString::fromLatin1(n));
            if (it != defs.end()) {
                const QColor c = evalGtkColorExpr(it->second, defs);
                if (c.isValid()) return c;
            }
        }
        return {};
    };

    const QColor windowBg = pick({"window_bg_color", "theme_bg_color", "bg_color", "dialog_bg_color", "headerbar_bg_color"});
    const QColor textFg = pick({"window_fg_color", "theme_fg_color", "fg_color", "view_fg_color", "theme_text_color"});
    if (!windowBg.isValid() || !textFg.isValid()) {
        return out;
    }

    const bool dark = relativeLuminance(windowBg) < 0.42;
    QColor baseBg = pick({"view_bg_color", "theme_base_color", "base_color", "card_bg_color", "popover_bg_color"});
    if (!baseBg.isValid()) baseBg = dark ? windowBg.lighter(108) : windowBg.lighter(104);

    QColor altBase = pick({"card_bg_color", "popover_bg_color", "headerbar_bg_color", "sidebar_bg_color"});
    if (!altBase.isValid()) altBase = dark ? baseBg.lighter(112) : baseBg.darker(104);

    QColor buttonBg = pick({"headerbar_bg_color", "card_bg_color", "theme_bg_color"});
    if (!buttonBg.isValid()) buttonBg = dark ? windowBg.lighter(118) : windowBg.darker(107);

    QColor accent = pick({"accent_bg_color", "accent_color", "theme_selected_bg_color", "selected_bg_color", "link_color"});
    if (!accent.isValid()) accent = QColor(122, 162, 247);

    QColor accentFg = pick({"accent_fg_color", "theme_selected_fg_color", "selected_fg_color"});
    if (!accentFg.isValid()) {
        accentFg = relativeLuminance(accent) < 0.45 ? QColor(255, 255, 255) : QColor(18, 18, 22);
    }

    QColor borderCol = pick({"borders", "unfocused_borders", "border_color"});
    if (!borderCol.isValid()) {
        borderCol = blendColors(windowBg, textFg, 0.20);
    }

    out.palette = buildPaletteFromBaseColors(
        windowBg, baseBg, altBase, buttonBg, textFg, textFg, accent, accentFg, borderCol);
    out.sourceName = QStringLiteral("gtk");
    out.detailName = label;
    out.lastModified = latest;
    out.watchedPaths = visited;
    for (const QString& vf : visited) {
        out.watchedPaths.append(QFileInfo(vf).absolutePath());
    }
    out.valid = true;
    return out;
}

ParsedThemeCandidate ThemeEngine::parseGtkCss(const QString& configHome,
                                              const QString& dataHome,
                                              const QStringList& xdgDataDirs,
                                              const QString& gtkThemeName) {
    QString themeName = gtkThemeName;
    if (themeName.isEmpty()) {
        const auto ini = parseSimpleIni(configHome + QStringLiteral("/gtk-3.0/settings.ini"));
        if (auto sec = ini.find(QStringLiteral("Settings")); sec != ini.end()) {
            if (auto it = sec->second.find(QStringLiteral("gtk-theme-name")); it != sec->second.end()) {
                themeName = it->second;
            }
        }
    }

    // Priority list of GTK CSS entrypoints (user overrides + vernissage/XDG_DATA_DIRS GTK_THEME)
    QStringList candidateCss;
    candidateCss << (configHome + QStringLiteral("/gtk-4.0/gtk.css"));
    candidateCss << (configHome + QStringLiteral("/gtk-3.0/gtk.css"));

    if (!themeName.isEmpty()) {
        QStringList themeRoots;
        for (const QString& d : xdgDataDirs) {
            if (!d.isEmpty()) {
                themeRoots << (d + QStringLiteral("/themes"));
            }
        }
        themeRoots << (dataHome + QStringLiteral("/themes"))
                   << (QDir::homePath() + QStringLiteral("/.themes"))
                   << QStringLiteral("/usr/share/themes");

        for (const QString& root : themeRoots) {
            candidateCss << (root + QStringLiteral("/") + themeName + QStringLiteral("/gtk-4.0/gtk.css"));
            candidateCss << (root + QStringLiteral("/") + themeName + QStringLiteral("/gtk-3.0/gtk.css"));
        }
    }

    ParsedThemeCandidate best;
    QStringList extraWatch;
    extraWatch << (configHome + QStringLiteral("/gtk-4.0"))
               << (configHome + QStringLiteral("/gtk-3.0"));
    if (!xdgDataDirs.isEmpty() && !xdgDataDirs.first().isEmpty()) {
        extraWatch << xdgDataDirs.first();
    }

    for (const QString& css : candidateCss) {
        if (!QFileInfo::exists(css)) continue;
        const QString label = themeName.isEmpty() ? QFileInfo(css).dir().dirName() : themeName;
        ParsedThemeCandidate cand = parseGtkCssFile(css, label);
        if (cand.valid) {
            if (!best.valid || cand.lastModified > best.lastModified) {
                best = std::move(cand);
            }
        }
    }
    best.watchedPaths.append(extraWatch);
    return best;
}

ThemePalette ThemeEngine::deriveThemePalette(const QPalette& pal,
                                             const QString& sourceName,
                                             const QString& detailName,
                                             std::optional<QColor> portalAccent) {
    ThemePalette tp;
    tp.sourceName = sourceName;
    tp.detailName = detailName;

    const QColor window = pal.color(QPalette::Active, QPalette::Window);
    const QColor base = pal.color(QPalette::Active, QPalette::Base);
    const QColor altBase = pal.color(QPalette::Active, QPalette::AlternateBase);
    const QColor button = pal.color(QPalette::Active, QPalette::Button);
    const QColor text = pal.color(QPalette::Active, QPalette::WindowText);
    const QColor baseText = pal.color(QPalette::Active, QPalette::Text);
    const QColor mid = pal.color(QPalette::Active, QPalette::Mid);
    QColor accent = pal.color(QPalette::Active, QPalette::Highlight);
    QColor accentText = pal.color(QPalette::Active, QPalette::HighlightedText);

    if (portalAccent.has_value() && portalAccent->isValid() && sourceName == QStringLiteral("system")) {
        accent = *portalAccent;
        accentText = relativeLuminance(accent) < 0.45 ? QColor(255, 255, 255) : QColor(18, 18, 22);
    }

    tp.isDark = relativeLuminance(window) < 0.42;

    tp.canvasBg = window;
    const QColor gridInk = tp.isDark ? QColor(255, 255, 255) : QColor(0, 0, 0);
    tp.canvasGridMinor = withAlpha(gridInk, tp.isDark ? 18 : 20);
    tp.canvasGridMajor = withAlpha(gridInk, tp.isDark ? 38 : 42);

    tp.surfaceBg = base;
    tp.surfaceAltBg = (altBase.isValid() && altBase != base)
        ? altBase
        : (tp.isDark ? base.lighter(114) : base.darker(105));
    tp.surfaceBorder = (mid.isValid() && mid != window)
        ? withAlpha(blendColors(mid, text, 0.25), 170)
        : withAlpha(blendColors(window, text, 0.25), 160);

    tp.textPrimary = baseText.isValid() ? baseText : text;
    tp.textSecondary = blendColors(tp.textPrimary, window, 0.28);
    tp.textMuted = blendColors(tp.textPrimary, window, 0.52);

    tp.accent = accent;
    tp.accentText = accentText;
    tp.accentSoft = withAlpha(accent, tp.isDark ? 56 : 44);

    tp.selectionBorder = accent;
    tp.selectionFill = withAlpha(accent, tp.isDark ? 42 : 34);
    tp.handleFill = tp.isDark ? QColor(246, 246, 252) : QColor(255, 255, 255);
    tp.handleBorder = accent;

    // Notes look cohesive with the theme while remaining cleanly legible over the canvas
    QColor noteBase = blendColors(base, button, 0.35);
    if (std::abs(relativeLuminance(noteBase) - relativeLuminance(window)) < 0.025) {
        noteBase = tp.isDark ? window.lighter(126) : window.darker(106);
    }
    tp.noteBg = withAlpha(noteBase, 242);
    tp.noteBorder = blendColors(noteBase, tp.textPrimary, 0.26);
    tp.noteText = tp.textPrimary;

    tp.groupBg = withAlpha(accent, tp.isDark ? 20 : 18);
    tp.groupBorder = withAlpha(accent, tp.isDark ? 128 : 115);

    tp.danger = tp.isDark ? QColor(247, 118, 142) : QColor(204, 36, 56);
    tp.warning = tp.isDark ? QColor(224, 175, 104) : QColor(186, 120, 20);
    tp.success = tp.isDark ? QColor(158, 206, 106) : QColor(46, 140, 72);

    return tp;
}

QString ThemeEngine::buildDynamicAppStyleSheet(const ThemePalette& tp) {
    // Uses semantic palette colors dynamically derived from the active system theme
    return QStringLiteral(
        "QMenu {"
        "  background-color: %1;"
        "  color: %2;"
        "  border: 1px solid %3;"
        "  border-radius: 8px;"
        "  padding: 5px;"
        "}"
        "QMenu::item {"
        "  padding: 6px 24px 6px 12px;"
        "  border-radius: 5px;"
        "}"
        "QMenu::item:selected {"
        "  background-color: %4;"
        "  color: %5;"
        "}"
        "QMenu::separator {"
        "  height: 1px;"
        "  background: %3;"
        "  margin: 4px 8px;"
        "}"
        "QToolTip {"
        "  background-color: %1;"
        "  color: %2;"
        "  border: 1px solid %3;"
        "  border-radius: 6px;"
        "  padding: 4px 8px;"
        "}"
    ).arg(tp.surfaceBg.name(QColor::HexArgb),
          tp.textPrimary.name(QColor::HexArgb),
          tp.surfaceBorder.name(QColor::HexArgb),
          tp.accent.name(QColor::HexArgb),
          tp.accentText.name(QColor::HexArgb));
}

void ThemeEngine::reloadNow() {
    const QString configHome = useCustomRoots_
        ? customConfigHome_
        : (qEnvironmentVariableIsSet("XDG_CONFIG_HOME")
               ? qEnvironmentVariable("XDG_CONFIG_HOME")
               : (QDir::homePath() + QStringLiteral("/.config")));
    const QString dataHome = useCustomRoots_
        ? customDataHome_
        : (qEnvironmentVariableIsSet("XDG_DATA_HOME")
               ? qEnvironmentVariable("XDG_DATA_HOME")
               : (QDir::homePath() + QStringLiteral("/.local/share")));
    const QStringList xdgDataDirs = useCustomRoots_
        ? customXdgDataDirs_
        : qEnvironmentVariable("XDG_DATA_DIRS").split(':', Qt::SkipEmptyParts);
    const QString gtkTheme = useCustomRoots_
        ? customGtkTheme_
        : qEnvironmentVariable("GTK_THEME");

    ParsedThemeCandidate qt6ct = parseQt6ct(configHome, dataHome);
    ParsedThemeCandidate kvantum = parseKvantum(configHome, dataHome);
    ParsedThemeCandidate gtk = parseGtkCss(configHome, dataHome, xdgDataDirs, gtkTheme);

    // Collect all watchable paths across every theme source so live switches ALWAYS fire
    QStringList allWatch;
    allWatch << qt6ct.watchedPaths << kvantum.watchedPaths << gtk.watchedPaths;
    setupWatcher(allWatch);

    ParsedThemeCandidate systemCand;
    systemCand.palette = qApp ? qApp->palette() : QPalette();
    systemCand.sourceName = QStringLiteral("system");
    systemCand.detailName = (qApp && qApp->style()) ? qApp->style()->objectName() : QStringLiteral("qt6");
    systemCand.valid = true;

    ParsedThemeCandidate chosen;
    switch (sourcePref_) {
    case ThemeSourcePref::Qt6ct:
        chosen = qt6ct.valid ? qt6ct : systemCand;
        break;
    case ThemeSourcePref::Kvantum:
        chosen = kvantum.valid ? kvantum : systemCand;
        break;
    case ThemeSourcePref::GtkCss:
        chosen = gtk.valid ? gtk : systemCand;
        break;
    case ThemeSourcePref::SystemPalette:
        chosen = systemCand;
        break;
    case ThemeSourcePref::Auto: {
        // Smart selection:
        // 1. If qt6ct explicitly enables custom_palette, qt6ct is primary — UNLESS GTK/Lemma CSS or Kvantum
        //    is strictly newer and actively updated (e.g., vernissage theme switch wrote gtk.css / kvantum).
        const bool kvStyleActive = qt6ct.styleName.contains(QStringLiteral("kvantum"), Qt::CaseInsensitive)
            || (qApp && qApp->style() && qApp->style()->objectName().contains(QStringLiteral("kvantum"), Qt::CaseInsensitive));

        if (qt6ct.valid) {
            chosen = qt6ct;
            // If Kvantum or GTK/Lemma CSS was updated strictly more recently than a stale qt6ct file,
            // follow the most recently switched desktop theme live!
            if (kvStyleActive && kvantum.valid && kvantum.lastModified > chosen.lastModified.addSecs(3)) {
                chosen = kvantum;
            }
            if (gtk.valid && gtk.lastModified > chosen.lastModified.addSecs(3)) {
                chosen = gtk;
            }
        } else if (kvStyleActive && kvantum.valid) {
            chosen = kvantum;
            if (gtk.valid && gtk.lastModified > chosen.lastModified.addSecs(3)) {
                chosen = gtk;
            }
        } else if (gtk.valid) {
            chosen = gtk;
        } else if (kvantum.valid) {
            chosen = kvantum;
        } else {
            chosen = systemCand;
        }

        // Preserve qt6ct font & icon theme even when colors came from Kvantum/GTK
        if (!chosen.appFont.has_value() && qt6ct.appFont.has_value()) {
            chosen.appFont = qt6ct.appFont;
        }
        if (chosen.iconTheme.isEmpty() && !qt6ct.iconTheme.isEmpty()) {
            chosen.iconTheme = qt6ct.iconTheme;
        }
        break;
    }
    }

    applyResolvedTheme(chosen, false);
}

void ThemeEngine::applyResolvedTheme(const ParsedThemeCandidate& chosen, bool /*isStartup*/) {
    qtPalette_ = chosen.palette;
    theme_ = deriveThemePalette(qtPalette_, chosen.sourceName, chosen.detailName, portalAccent_);

    if (qApp) {
        applyingInternalPalette_ = true;

        // Refresh Kvantum style live if Kvantum is selected
        if (chosen.sourceName == QStringLiteral("kvantum") &&
            QStyleFactory::keys().contains(QStringLiteral("kvantum"), Qt::CaseInsensitive)) {
            if (auto* st = QStyleFactory::create(QStringLiteral("kvantum"))) {
                qApp->setStyle(st);
            }
        }

        qApp->setPalette(qtPalette_);
        if (chosen.appFont.has_value()) {
            qApp->setFont(*chosen.appFont);
        }
        if (!chosen.iconTheme.isEmpty()) {
            QIcon::setThemeName(chosen.iconTheme);
        }
        qApp->setStyleSheet(buildDynamicAppStyleSheet(theme_));

        applyingInternalPalette_ = false;
    }

    emit themeChanged(theme_);
}

void ThemeEngine::setupWatcher(const QStringList& paths) {
    std::unordered_set<QString> uniquePaths;
    for (const QString& raw : paths) {
        if (raw.isEmpty()) continue;
        QFileInfo fi(raw);
        if (fi.exists()) {
            uniquePaths.insert(fi.absoluteFilePath());
            if (fi.isSymLink()) {
                const QString canon = fi.canonicalFilePath();
                if (!canon.isEmpty() && QFileInfo::exists(canon)) {
                    uniquePaths.insert(canon);
                    uniquePaths.insert(QFileInfo(canon).absolutePath());
                }
            }
            // Always watch parent directory so atomic rename/replace is caught!
            const QString parentDir = fi.absolutePath();
            if (QFileInfo::exists(parentDir)) {
                uniquePaths.insert(parentDir);
            }
        } else {
            // Even if file doesn't exist yet, watch its parent dir if it exists
            const QString parentDir = fi.absolutePath();
            if (QFileInfo::exists(parentDir)) {
                uniquePaths.insert(parentDir);
            }
        }
    }

    const QStringList curFiles = watcher_.files();
    const QStringList curDirs = watcher_.directories();
    std::unordered_set<QString> currentlyWatched;
    for (const auto& p : curFiles) currentlyWatched.insert(p);
    for (const auto& p : curDirs) currentlyWatched.insert(p);

    for (const auto& p : currentlyWatched) {
        if (!uniquePaths.contains(p)) {
            watcher_.removePath(p);
        }
    }
    for (const auto& p : uniquePaths) {
        if (!currentlyWatched.contains(p)) {
            watcher_.addPath(p);
        }
    }
}

QString ThemeEngine::activeSourceDescription() const {
    if (theme_.detailName.isEmpty()) {
        return theme_.sourceName;
    }
    return QStringLiteral("%1 (%2)").arg(theme_.sourceName, theme_.detailName);
}

QStringList ThemeEngine::watchedPaths() const {
    QStringList out = watcher_.files();
    out.append(watcher_.directories());
    out.sort();
    return out;
}

bool ThemeEngine::eventFilter(QObject* watched, QEvent* event) {
    if (!applyingInternalPalette_ && event &&
        (event->type() == QEvent::ApplicationPaletteChange ||
         event->type() == QEvent::ThemeChange)) {
        debounceTimer_.start();
    }
    return QObject::eventFilter(watched, event);
}

} // namespace pureclone
