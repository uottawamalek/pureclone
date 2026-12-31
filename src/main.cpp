#include "core/Settings.h"
#include "theme/ThemeEngine.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QSurfaceFormat>

int main(int argc, char* argv[]) {
    // Request crisp hardware-accelerated OpenGL 3.3 Core + alpha channel for Wayland translucency
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::DefaultRenderableType);
    fmt.setVersion(3, 3);
    fmt.setProfile(QSurfaceFormat::CoreProfile);
    fmt.setAlphaBufferSize(8);
    fmt.setSamples(4);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PureClone"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setOrganizationName(QStringLiteral("pureclone"));
    app.setDesktopFileName(QStringLiteral("pureclone"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Ultra-fast, theme-following PureRef replacement for Linux/Wayland."));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption reloadThemeOpt(QStringLiteral("reload-theme"),
        QStringLiteral("Signal all running PureClone windows to reload the active system theme live."));
    QCommandLineOption clickThroughOpt(QStringLiteral("toggle-clickthrough"),
        QStringLiteral("Toggle Wayland click-through tracing mode on running PureClone window(s)."));
    QCommandLineOption transparentOpt(QStringLiteral("transparent"),
        QStringLiteral("Start with a transparent overlay canvas background."));
    QCommandLineOption newBoardOpt(QStringLiteral("new"),
        QStringLiteral("Start a blank board instead of restoring the last opened board."));
    parser.addOption(reloadThemeOpt);
    parser.addOption(clickThroughOpt);
    parser.addOption(transparentOpt);
    parser.addOption(newBoardOpt);
    parser.addPositionalArgument(QStringLiteral("files"),
        QStringLiteral("Optional .pclone/.pur board or image files to open."),
        QStringLiteral("[files...]"));
    parser.process(app);

    // Fast IPC-only CLI flags (no window creation needed!)
    if (parser.isSet(reloadThemeOpt)) {
        pureclone::MainWindow::sendIpcCommandToRunningInstances("reload-theme");
        return 0;
    }
    if (parser.isSet(clickThroughOpt)) {
        pureclone::MainWindow::sendIpcCommandToRunningInstances("toggle-clickthrough");
        return 0;
    }

    pureclone::SettingsManager settings;
    settings.load();

    pureclone::ThemeEngine themeEngine;
    themeEngine.setSourcePreference(settings.data().themeSource);
    themeEngine.initialize();
    themeEngine.installSignalHandler();

    pureclone::MainWindow win(themeEngine, settings);
    if (parser.isSet(transparentOpt)) {
        win.scene().setBgMode(pureclone::CanvasBgMode::Transparent);
    }

    const QStringList args = parser.positionalArguments();
    if (!args.isEmpty()) {
        if (args.size() == 1 && (args.first().endsWith(QStringLiteral(".pclone"), Qt::CaseInsensitive) ||
                                 args.first().endsWith(QStringLiteral(".pur"), Qt::CaseInsensitive))) {
            win.openBoardFile(args.first());
        } else {
            win.importLocalPaths(args, {0.0, 0.0}, !settings.data().embedImagesByDefault);
        }
    } else if (!parser.isSet(newBoardOpt) && settings.data().restoreLastBoard &&
               !settings.data().lastBoardPath.isEmpty() &&
               QFileInfo::exists(settings.data().lastBoardPath)) {
        win.openBoardFile(settings.data().lastBoardPath);
    } else if (!parser.isSet(newBoardOpt) && QFileInfo::exists(pureclone::SettingsManager::autoSaveFilePath())) {
        // Recover unsaved work after an unexpected crash
        win.openBoardFile(pureclone::SettingsManager::autoSaveFilePath());
    }

    win.show();
    return app.exec();
}
