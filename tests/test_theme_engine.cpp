#include "theme/ThemeEngine.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

using namespace pureclone;

class TestThemeEngine : public QObject {
    Q_OBJECT
private slots:
    void testQt6ct21RoleParsing() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString cfg = tmp.filePath("config");
        const QString data = tmp.filePath("data");
        QDir().mkpath(cfg + "/qt6ct/colors");

        const QString schemeFile = cfg + "/qt6ct/colors/tokyonight.conf";
        {
            QFile f(schemeFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            // 21 colors (qt6ct 0.11 format including Accent at index 20)
            f.write("[ColorScheme]\n"
                    "active_colors=#ffc0caf5, #ff24283b, #ff414868, #ff343b58, #ff16161e, #ff292e42, "
                    "#ffc0caf5, #ffffffff, #ffc0caf5, #ff1a1b26, #ff1f2335, #ff000000, "
                    "#ff7aa2f7, #ff15161e, #ff7dcfff, #ffbb9af7, #ff24283b, #ff1a1b26, "
                    "#ffc0caf5, #ff565f89, #ff7aa2f7\n");
        }
        {
            QFile f(cfg + "/qt6ct/qt6ct.conf");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("[Appearance]\n"
                    "custom_palette=true\n"
                    "color_scheme_path=" + schemeFile.toUtf8() + "\n"
                    "style=Fusion\n"
                    "icon_theme=Papirus-Dark\n");
        }

        const auto cand = ThemeEngine::parseQt6ct(cfg, data);
        QVERIFY(cand.valid);
        QCOMPARE(cand.sourceName, QStringLiteral("qt6ct"));
        QCOMPARE(cand.detailName, QStringLiteral("tokyonight"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Window), QColor("#1f2335"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Base), QColor("#1a1b26"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Highlight), QColor("#7aa2f7"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Accent), QColor("#7aa2f7"));

        const ThemePalette tp = ThemeEngine::deriveThemePalette(cand.palette, cand.sourceName, cand.detailName);
        QVERIFY(tp.isDark);
        QCOMPARE(tp.canvasBg, QColor("#1f2335"));
        QCOMPARE(tp.accent, QColor("#7aa2f7"));
    }

    void testKvantumParsing() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString cfg = tmp.filePath("config");
        const QString data = tmp.filePath("data");
        QDir().mkpath(cfg + "/Kvantum/RosePine");

        {
            QFile f(cfg + "/Kvantum/kvantum.kvconfig");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("[General]\ntheme=RosePine\n");
        }
        {
            QFile f(cfg + "/Kvantum/RosePine/RosePine.kvconfig");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("[GeneralColors]\n"
                    "window.color=#191724\n"
                    "base.color=#1f1d2e\n"
                    "text.color=#e0def4\n"
                    "highlight.color=#ebbcba\n"
                    "highlight.text.color=#191724\n");
        }

        const auto cand = ThemeEngine::parseKvantum(cfg, data);
        QVERIFY(cand.valid);
        QCOMPARE(cand.sourceName, QStringLiteral("kvantum"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Window), QColor("#191724"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Highlight), QColor("#ebbcba"));
    }

    void testGtkLemmaXdgDataDirsAndCssExpressions() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString cfg = tmp.filePath("config");
        const QString data = tmp.filePath("data");
        const QString vernissageXdg = tmp.filePath("vernissage/lemma/themes/out/xdg");
        const QString lemmaGtkDir = vernissageXdg + "/themes/Lemma/gtk-3.0";
        QDir().mkpath(lemmaGtkDir);

        {
            QFile f(lemmaGtkDir + "/palette.css");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("@define-color base_bg #fbf1c7;\n"
                    "@define-color base_fg #3c3836;\n"
                    "@define-color gruv_accent rgb(214, 93, 14);\n");
        }
        {
            QFile f(lemmaGtkDir + "/gtk.css");
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("@import url(\"palette.css\");\n"
                    "@define-color window_bg_color @base_bg;\n"
                    "@define-color window_fg_color @base_fg;\n"
                    "@define-color accent_bg_color @gruv_accent;\n"
                    "@define-color borders mix(@base_bg, @base_fg, 0.25);\n");
        }

        const auto cand = ThemeEngine::parseGtkCss(cfg, data, {vernissageXdg}, QStringLiteral("Lemma"));
        QVERIFY(cand.valid);
        QCOMPARE(cand.sourceName, QStringLiteral("gtk"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Window), QColor("#fbf1c7"));
        QCOMPARE(cand.palette.color(QPalette::Active, QPalette::Highlight), QColor(214, 93, 14));

        const ThemePalette tp = ThemeEngine::deriveThemePalette(cand.palette, cand.sourceName, cand.detailName);
        QVERIFY(!tp.isDark); // Light Gruvbox theme!
    }

    void testLiveAtomicReplaceHotReload() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString cfg = tmp.filePath("config");
        const QString data = tmp.filePath("data");
        const QString xdgOut = tmp.filePath("xdg");
        const QString gtkDir = xdgOut + "/themes/Lemma/gtk-3.0";
        QDir().mkpath(gtkDir);

        const QString cssPath = gtkDir + "/gtk.css";
        {
            QFile f(cssPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("@define-color window_bg_color #11111b;\n"
                    "@define-color window_fg_color #cdd6f4;\n"
                    "@define-color accent_bg_color #89b4fa;\n");
        }

        ThemeEngine engine;
        engine.setCustomSearchRoots(cfg, data, {xdgOut}, QStringLiteral("Lemma"));
        engine.initialize();
        QCOMPARE(engine.palette().canvasBg, QColor("#11111b"));
        QVERIFY(engine.palette().isDark);

        QSignalSpy spy(&engine, &ThemeEngine::themeChanged);

        // Simulate atomic theme switch (write .tmp and rename over gtk.css, just like vernissage!)
        const QString tmpCss = gtkDir + "/gtk.css.new";
        {
            QFile f(tmpCss);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
            f.write("@define-color window_bg_color #eff1f5;\n"
                    "@define-color window_fg_color #4c4f69;\n"
                    "@define-color accent_bg_color #1e66f5;\n");
        }
        QFile::remove(cssPath);
        QVERIFY(QFile::rename(tmpCss, cssPath));

        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
        QCOMPARE(engine.palette().canvasBg, QColor("#eff1f5"));
        QCOMPARE(engine.palette().accent, QColor("#1e66f5"));
        QVERIFY(!engine.palette().isDark);
    }
};

QTEST_MAIN(TestThemeEngine)
#include "test_theme_engine.moc"
