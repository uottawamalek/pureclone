#pragma once

#include "CanvasWidget.h"
#include "CommandPalette.h"
#include "core/BoardFormat.h"
#include "core/MediaStore.h"
#include "core/Scene.h"
#include "core/Settings.h"
#include "core/UndoStack.h"
#include "theme/ThemeEngine.h"

#include <QLocalServer>
#include <QMainWindow>
#include <QNetworkAccessManager>
#include <QTimer>

namespace pureclone {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(ThemeEngine& themeEngine, SettingsManager& settings, QWidget* parent = nullptr);
    ~MainWindow() override;

    bool openBoardFile(const QString& path);
    void importLocalPaths(const QStringList& paths, const QPointF& dropWorldPos, bool forceLinked = false);
    void importRemoteUrls(const QList<QUrl>& urls, const QPointF& dropWorldPos);
    void importRawImage(const QImage& img, const QPointF& dropWorldPos, const QString& name = {});

    void setClickThrough(bool enabled);
    [[nodiscard]] bool isClickThrough() const { return clickThrough_; }

    CanvasWidget* canvas() { return canvas_; }
    Scene& scene() { return scene_; }

    // Static IPC broadcast helper used by CLI flags (--reload-theme, --toggle-clickthrough)
    static int sendIpcCommandToRunningInstances(const QByteArray& command);

protected:
    void closeEvent(QCloseEvent* ev) override;

private slots:
    void onShortcutAction(const QString& actionId);
    void onContextMenuRequested(const QPoint& globalPos);
    void onOpenCommandPalette();
    void onThemeChanged(const pureclone::ThemePalette& palette);
    void onAutoSaveTick();
    void onNewIpcConnection();

private:
    void setupIpcServer();
    void handleIpcCommand(const QByteArray& cmd);
    void updateWindowTitle();

    void actionNewBoard();
    void actionOpenBoard();
    void actionImportImages(bool linked);
    bool actionSaveBoard(bool saveAs = false);
    void actionExportImage();
    void actionPaste();
    void actionOpenPreferences();
    void actionPickCustomBgColor();

    ThemeEngine& themeEngine_;
    SettingsManager& settings_;

    Scene scene_;
    MediaStore media_;
    UndoStack undo_;

    CanvasWidget* canvas_ = nullptr;
    CommandPalette* palettePopup_ = nullptr;
    QNetworkAccessManager* net_ = nullptr;
    QLocalServer* ipcServer_ = nullptr;
    QString ipcSocketName_;
    QTimer autoSaveTimer_;

    QString currentFilePath_;
    bool clickThrough_ = false;
};

} // namespace pureclone
