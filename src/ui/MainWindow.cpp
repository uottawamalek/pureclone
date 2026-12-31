#include "MainWindow.h"

#include "ContextMenu.h"
#include "KeymapDialog.h"
#include "core/LayoutEngine.h"
#include "core/PurImporter.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QColorDialog>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QLocalSocket>
#include <QMessageBox>
#include <QMimeData>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QWindow>

#include <algorithm>
#include <unordered_set>

namespace pureclone {

namespace {

bool isSupportedImagePath(const QString& path) {
    static const std::unordered_set<QString> kExts{
        QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"),
        QStringLiteral("webp"), QStringLiteral("gif"), QStringLiteral("svg"),
        QStringLiteral("bmp"), QStringLiteral("tif"), QStringLiteral("tiff"),
        QStringLiteral("tga"), QStringLiteral("ico"), QStringLiteral("icns"),
        QStringLiteral("ppm"), QStringLiteral("pgm"), QStringLiteral("pbm"),
    };
    return kExts.contains(QFileInfo(path).suffix().toLower());
}

QString ipcDirectory() {
    QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (base.isEmpty()) base = QDir::tempPath();
    return base + QStringLiteral("/pureclone-ipc");
}

} // namespace

MainWindow::MainWindow(ThemeEngine& themeEngine, SettingsManager& settings, QWidget* parent)
    : QMainWindow(parent), themeEngine_(themeEngine), settings_(settings) {
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAutoFillBackground(false);
    setWindowFlags(Qt::Window);
    resize(1280, 820);

    canvas_ = new CanvasWidget(scene_, media_, undo_, settings_, this);
    setCentralWidget(canvas_);

    palettePopup_ = new CommandPalette(this);
    net_ = new QNetworkAccessManager(this);

    connect(canvas_, &CanvasWidget::contextMenuRequested, this, &MainWindow::onContextMenuRequested);
    connect(canvas_, &CanvasWidget::commandPaletteRequested, this, &MainWindow::onOpenCommandPalette);
    connect(canvas_, &CanvasWidget::shortcutActionTriggered, this, &MainWindow::onShortcutAction);
    connect(canvas_, &CanvasWidget::filesDropped, this,
            [this](const QStringList& paths, const QPointF& wp) {
                importLocalPaths(paths, wp, !settings_.data().embedImagesByDefault);
            });
    connect(canvas_, &CanvasWidget::urlsDropped, this, &MainWindow::importRemoteUrls);
    connect(canvas_, &CanvasWidget::imageDropped, this,
            [this](const QImage& img, const QPointF& wp) { importRawImage(img, wp); });

    connect(&undo_, &UndoStack::stackChanged, this, &MainWindow::updateWindowTitle);
    connect(&themeEngine_, &ThemeEngine::themeChanged, this, &MainWindow::onThemeChanged);
    connect(&settings_, &SettingsManager::settingsChanged, this, [this]() {
        if (settings_.data().autoSaveEnabled) {
            autoSaveTimer_.start(settings_.data().autoSaveIntervalSec * 1000);
        } else {
            autoSaveTimer_.stop();
        }
    });

    connect(&autoSaveTimer_, &QTimer::timeout, this, &MainWindow::onAutoSaveTick);
    if (settings_.data().autoSaveEnabled) {
        autoSaveTimer_.start(settings_.data().autoSaveIntervalSec * 1000);
    }

    onThemeChanged(themeEngine_.palette());
    setupIpcServer();
    updateWindowTitle();
}

MainWindow::~MainWindow() {
    if (ipcServer_) {
        ipcServer_->close();
        if (!ipcSocketName_.isEmpty()) {
            QLocalServer::removeServer(ipcSocketName_);
        }
    }
}

void MainWindow::setupIpcServer() {
    const QString dir = ipcDirectory();
    QDir().mkpath(dir);
    ipcSocketName_ = dir + QStringLiteral("/inst-%1.sock").arg(QCoreApplication::applicationPid());
    QLocalServer::removeServer(ipcSocketName_);

    ipcServer_ = new QLocalServer(this);
    connect(ipcServer_, &QLocalServer::newConnection, this, &MainWindow::onNewIpcConnection);
    ipcServer_->listen(ipcSocketName_);
}

void MainWindow::onNewIpcConnection() {
    while (auto* sock = ipcServer_->nextPendingConnection()) {
        connect(sock, &QLocalSocket::readyRead, this, [this, sock]() {
            const QByteArray cmd = sock->readAll().trimmed();
            handleIpcCommand(cmd);
            sock->disconnectFromServer();
        });
        connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
    }
}

void MainWindow::handleIpcCommand(const QByteArray& cmd) {
    if (cmd == "reload-theme") {
        themeEngine_.reloadNow();
        canvas_->showToast(QStringLiteral("Theme reloaded: %1").arg(themeEngine_.activeSourceDescription()));
    } else if (cmd == "toggle-clickthrough") {
        setClickThrough(!clickThrough_);
    } else if (cmd == "raise") {
        showNormal();
        raise();
        activateWindow();
    }
}

int MainWindow::sendIpcCommandToRunningInstances(const QByteArray& command) {
    QDir dir(ipcDirectory());
    if (!dir.exists()) return 0;

    int delivered = 0;
    const QStringList entries = dir.entryList({QStringLiteral("inst-*.sock")}, QDir::System | QDir::Files);
    for (const QString& entry : entries) {
        const QString fullPath = dir.filePath(entry);
        QLocalSocket sock;
        sock.connectToServer(fullPath);
        if (sock.waitForConnected(250)) {
            sock.write(command);
            sock.flush();
            sock.waitForBytesWritten(250);
            sock.disconnectFromServer();
            ++delivered;
        } else {
            // Stale socket from crashed process
            QFile::remove(fullPath);
        }
    }
    return delivered;
}

void MainWindow::setClickThrough(bool enabled) {
    clickThrough_ = enabled;
    setAttribute(Qt::WA_TransparentForMouseEvents, enabled);
    if (auto* wh = windowHandle()) {
        wh->setFlag(Qt::WindowTransparentForInput, enabled);
        wh->setMask(QRegion());
    }
    canvas_->setClickThroughIndicator(enabled);
    canvas_->update();
    canvas_->showToast(enabled
        ? QStringLiteral("Click-Through ON — toggle back via `pureclone --toggle-clickthrough`")
        : QStringLiteral("Click-Through OFF"), 3200);
}

void MainWindow::onThemeChanged(const ThemePalette& palette) {
    canvas_->setTheme(palette);
    palettePopup_->setTheme(palette);
}

void MainWindow::updateWindowTitle() {
    const QString name = currentFilePath_.isEmpty()
        ? QStringLiteral("Untitled")
        : QFileInfo(currentFilePath_).completeBaseName();
    const bool dirty = !undo_.isClean();
    setWindowTitle(QStringLiteral("%1%2 — PureClone").arg(name, dirty ? QStringLiteral("*") : QString()));
    canvas_->setBoardMeta(name, dirty);
}

void MainWindow::onAutoSaveTick() {
    if (undo_.isClean() || scene_.isEmpty()) return;
    const QString recoveryPath = SettingsManager::autoSaveFilePath();
    BoardFormat::save(recoveryPath, scene_, media_, canvas_->camera().state());
}

void MainWindow::closeEvent(QCloseEvent* ev) {
    if (!undo_.isClean() && !scene_.isEmpty()) {
        const auto ans = QMessageBox::question(
            this,
            QStringLiteral("Save Changes?"),
            QStringLiteral("This reference board has unsaved changes. Save before closing?"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
            QMessageBox::Save);
        if (ans == QMessageBox::Cancel) {
            ev->ignore();
            return;
        }
        if (ans == QMessageBox::Save && !actionSaveBoard(false)) {
            ev->ignore();
            return;
        }
    }
    // Clean exit: remove crash-recovery autosave
    QFile::remove(SettingsManager::autoSaveFilePath());
    settings_.save();
    ev->accept();
}

// --- Board & Media Ingestion ---

bool MainWindow::openBoardFile(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == QStringLiteral("pur") || (!BoardFormat::isPcloneFile(path) && ext != QStringLiteral("pclone"))) {
        const auto imp = PurImporter::importFile(path, scene_, media_);
        if (!imp.ok) {
            canvas_->showToast(QStringLiteral("Import failed: %1").arg(imp.error), 3500);
            return false;
        }
        currentFilePath_.clear(); // Prompt to save as native .pclone
        undo_.clear();
        canvas_->fitAll(false);
        updateWindowTitle();
        canvas_->showToast(imp.warning.isEmpty()
            ? QStringLiteral("Imported %1 images & %2 notes from .pur").arg(imp.importedImages).arg(imp.importedNotes)
            : imp.warning, 3500);
        return true;
    }

    const auto res = BoardFormat::load(path, scene_, media_);
    if (!res.ok) {
        canvas_->showToast(QStringLiteral("Failed to open: %1").arg(res.error), 3500);
        return false;
    }

    currentFilePath_ = QFileInfo(path).absoluteFilePath();
    canvas_->camera().setState(res.camera);
    undo_.clear();
    undo_.markClean();
    settings_.addRecentBoard(currentFilePath_);
    updateWindowTitle();
    canvas_->update();

    if (res.missingLinkedFiles > 0) {
        canvas_->showToast(QStringLiteral("Loaded %1 items (%2 linked files missing)")
                               .arg(res.loadedItems).arg(res.missingLinkedFiles), 3500);
    } else {
        canvas_->showToast(QStringLiteral("Opened %1 (%2 items)")
                               .arg(QFileInfo(path).fileName()).arg(res.loadedItems));
    }
    return true;
}

void MainWindow::importLocalPaths(const QStringList& paths, const QPointF& dropWorldPos, bool forceLinked) {
    if (paths.empty()) return;

    // Single .pclone or .pur board dropped directly? Open it!
    if (paths.size() == 1) {
        const QString ext = QFileInfo(paths.first()).suffix().toLower();
        if (ext == QStringLiteral("pclone") || ext == QStringLiteral("pur")) {
            openBoardFile(paths.first());
            return;
        }
    }

    // Expand directories recursively for folder drops
    QStringList imageFiles;
    for (const QString& p : paths) {
        QFileInfo fi(p);
        if (fi.isDir()) {
            QDirIterator it(p, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString f = it.next();
                if (isSupportedImagePath(f)) imageFiles.append(f);
            }
        } else if (fi.isFile() && isSupportedImagePath(p)) {
            imageFiles.append(p);
        }
    }
    if (imageFiles.isEmpty()) return;

    std::vector<SceneItem> newItems;
    std::vector<ItemId> newIds;
    newItems.reserve(static_cast<size_t>(imageFiles.size()));
    const int64_t baseZ = scene_.nextTopZ();

    for (qsizetype i = 0; i < imageFiles.size(); ++i) {
        const QString& filePath = imageFiles[i];
        const MediaInfo mi = media_.registerFile(filePath, forceLinked);
        if (!mi.pixelSize.isValid() || mi.pixelSize.isEmpty()) continue;

        SceneItem item;
        item.id = scene_.allocateId();
        item.type = ItemType::Image;
        item.mediaHash = mi.hash;
        item.sourcePath = QFileInfo(filePath).absoluteFilePath();
        item.linked = forceLinked;
        item.pixelSize = mi.pixelSize;
        item.isAnimated = mi.isAnimated;
        item.isVector = mi.isVector;
        item.name = QFileInfo(filePath).fileName();
        item.transform.pos = dropWorldPos;
        item.zIndex = baseZ + i;
        item.selected = true;
        newIds.push_back(item.id);
        newItems.push_back(std::move(item));
    }
    if (newItems.empty()) return;

    // Add items inside a single Undoable command & neatly pack multi-image drops
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Import %1 Images").arg(newItems.size()),
        [this, newItems, newIds, dropWorldPos]() {
            scene_.clearSelection();
            scene_.restoreItems(newItems);
            scene_.selectItems(newIds, false);
            if (newIds.size() > 1) {
                const auto packed = LayoutEngine::arrange(scene_, newIds, ArrangeMode::OptimalPack, 14.0);
                LayoutEngine::applySnapshot(scene_, packed);
                // Re-center packed cluster on dropWorldPos
                const QRectF b = scene_.selectionBounds();
                const QPointF delta = dropWorldPos - b.center();
                for (ItemId id : newIds) {
                    if (auto* it = scene_.findItem(id)) it->transform.pos += delta;
                }
                scene_.notifyChanged();
            }
        },
        [this, newIds]() {
            scene_.removeItems(newIds);
        }));

    if (scene_.itemCount() == newItems.size()) {
        canvas_->fitAll(settings_.data().smoothAnimations);
    }
    canvas_->showToast(QStringLiteral("Added %1 %2%3")
                           .arg(newItems.size())
                           .arg(newItems.size() == 1 ? QStringLiteral("image") : QStringLiteral("images"))
                           .arg(forceLinked ? QStringLiteral(" (linked)") : QString()));
}

void MainWindow::importRawImage(const QImage& img, const QPointF& dropWorldPos, const QString& name) {
    if (img.isNull()) return;
    const MediaInfo mi = media_.registerImage(img, name);
    if (!mi.pixelSize.isValid()) return;

    SceneItem item;
    item.id = scene_.allocateId();
    item.type = ItemType::Image;
    item.mediaHash = mi.hash;
    item.pixelSize = mi.pixelSize;
    item.name = name.isEmpty() ? QStringLiteral("Pasted Image") : name;
    item.transform.pos = dropWorldPos;
    item.zIndex = scene_.nextTopZ();
    item.selected = true;
    const ItemId id = item.id;

    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Add Image"),
        [this, item]() {
            scene_.clearSelection();
            scene_.addItem(item);
        },
        [this, id]() { scene_.removeItem(id); }));
}

void MainWindow::importRemoteUrls(const QList<QUrl>& urls, const QPointF& dropWorldPos) {
    for (const QUrl& url : urls) {
        if (!url.isValid()) continue;
        canvas_->showToast(QStringLiteral("Fetching %1...").arg(url.fileName().isEmpty() ? url.host() : url.fileName()));

        QNetworkRequest req(url);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("PureClone/1.0"));
        QNetworkReply* reply = net_->get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, url, dropWorldPos]() {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError) {
                canvas_->showToast(QStringLiteral("Download failed: %1").arg(reply->errorString()), 3000);
                return;
            }
            const QByteArray data = reply->readAll();
            const MediaInfo mi = media_.registerBytes(data, url.fileName());
            if (!mi.pixelSize.isValid() || mi.pixelSize.isEmpty()) {
                canvas_->showToast(QStringLiteral("URL did not return a readable image"), 2800);
                return;
            }

            SceneItem item;
            item.id = scene_.allocateId();
            item.type = ItemType::Image;
            item.mediaHash = mi.hash;
            item.sourcePath = url.toString();
            item.pixelSize = mi.pixelSize;
            item.isAnimated = mi.isAnimated;
            item.isVector = mi.isVector;
            item.name = url.fileName().isEmpty() ? url.host() : url.fileName();
            item.transform.pos = dropWorldPos;
            item.zIndex = scene_.nextTopZ();
            item.selected = true;
            const ItemId id = item.id;

            undo_.push(std::make_unique<LambdaCommand>(
                QStringLiteral("Drop Web Image"),
                [this, item]() {
                    scene_.clearSelection();
                    scene_.addItem(item);
                },
                [this, id]() { scene_.removeItem(id); }));
            canvas_->showToast(QStringLiteral("Loaded %1").arg(item.name));
        });
    }
}

// --- File & UI Actions ---

void MainWindow::actionNewBoard() {
    if (!undo_.isClean() && !scene_.isEmpty()) {
        const auto ans = QMessageBox::question(
            this, QStringLiteral("New Board"),
            QStringLiteral("Discard unsaved changes and start a fresh board?"),
            QMessageBox::Yes | QMessageBox::Cancel);
        if (ans != QMessageBox::Yes) return;
    }
    scene_.clear();
    media_.clear();
    undo_.clear();
    currentFilePath_.clear();
    canvas_->resetCamera(false);
    updateWindowTitle();
    canvas_->showToast(QStringLiteral("New Board"));
}

void MainWindow::actionOpenBoard() {
    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Open Reference Board"),
        currentFilePath_.isEmpty() ? QDir::homePath() : QFileInfo(currentFilePath_).absolutePath(),
        QStringLiteral("Reference Boards (*.pclone *.pur);;PureClone Boards (*.pclone);;PureRef Boards (*.pur);;All Files (*)"));
    if (!path.isEmpty()) {
        openBoardFile(path);
    }
}

void MainWindow::actionImportImages(bool linked) {
    const QStringList paths = QFileDialog::getOpenFileNames(
        this,
        linked ? QStringLiteral("Import Linked Images") : QStringLiteral("Import Images"),
        QDir::homePath(),
        QStringLiteral("Images (*.png *.jpg *.jpeg *.webp *.gif *.svg *.bmp *.tiff *.tga *.ico);;All Files (*)"));
    if (!paths.isEmpty()) {
        importLocalPaths(paths, canvas_->lastCursorWorldPos(), linked);
    }
}

bool MainWindow::actionSaveBoard(bool saveAs) {
    QString target = currentFilePath_;
    if (saveAs || target.isEmpty()) {
        target = QFileDialog::getSaveFileName(
            this,
            QStringLiteral("Save PureClone Board"),
            target.isEmpty() ? (QDir::homePath() + QStringLiteral("/board.pclone")) : target,
            QStringLiteral("PureClone Boards (*.pclone)"));
        if (target.isEmpty()) return false;
        if (!target.endsWith(QStringLiteral(".pclone"), Qt::CaseInsensitive)) {
            target += QStringLiteral(".pclone");
        }
    }

    QString err;
    if (!BoardFormat::save(target, scene_, media_, canvas_->camera().state(), &err)) {
        QMessageBox::warning(this, QStringLiteral("Save Failed"), err);
        return false;
    }
    currentFilePath_ = QFileInfo(target).absoluteFilePath();
    undo_.markClean();
    settings_.addRecentBoard(currentFilePath_);
    updateWindowTitle();
    canvas_->showToast(QStringLiteral("Saved %1").arg(QFileInfo(target).fileName()));
    return true;
}

void MainWindow::actionExportImage() {
    if (scene_.isEmpty()) return;
    const bool selOnly = scene_.selectedCount() > 0;
    const QString path = QFileDialog::getSaveFileName(
        this,
        selOnly ? QStringLiteral("Export Selection as Image") : QStringLiteral("Export Board as Image"),
        QDir::homePath() + QStringLiteral("/export.png"),
        QStringLiteral("PNG Image (*.png);;JPEG Image (*.jpg);;WebP Image (*.webp)"));
    if (path.isEmpty()) return;

    const QImage img = canvas_->renderExportImage(selOnly, 8192.0);
    if (img.isNull() || !img.save(path)) {
        canvas_->showToast(QStringLiteral("Export failed"), 2800);
        return;
    }
    canvas_->showToast(QStringLiteral("Exported %1×%2 to %3")
                           .arg(img.width()).arg(img.height()).arg(QFileInfo(path).fileName()));
}

void MainWindow::actionPaste() {
    auto* cb = QGuiApplication::clipboard();
    if (!cb) return;
    const QMimeData* md = cb->mimeData();
    if (!md) return;
    const QPointF wp = canvas_->lastCursorWorldPos();

    if (md->hasImage()) {
        const QImage img = cb->image();
        if (!img.isNull()) {
            importRawImage(img, wp);
            return;
        }
    }
    if (md->hasUrls()) {
        QStringList local;
        QList<QUrl> remote;
        for (const QUrl& u : md->urls()) {
            if (u.isLocalFile()) local.append(u.toLocalFile());
            else if (u.scheme().startsWith(QStringLiteral("http"))) remote.append(u);
        }
        if (!local.isEmpty()) importLocalPaths(local, wp, !settings_.data().embedImagesByDefault);
        if (!remote.isEmpty()) importRemoteUrls(remote, wp);
        if (!local.isEmpty() || !remote.isEmpty()) return;
    }
    if (md->hasText()) {
        const QString txt = md->text().trimmed();
        const QUrl u(txt);
        if (u.isValid() && u.scheme().startsWith(QStringLiteral("http"))) {
            importRemoteUrls({u}, wp);
        } else if (QFileInfo::exists(txt) && isSupportedImagePath(txt)) {
            importLocalPaths({txt}, wp, !settings_.data().embedImagesByDefault);
        } else if (!txt.isEmpty()) {
            canvas_->addNoteAt(wp, txt, false);
        }
    }
}

void MainWindow::actionOpenPreferences() {
    KeymapDialog dlg(settings_, themeEngine_, canvas_->textureCache().stats(), this);
    dlg.exec();
}

void MainWindow::actionPickCustomBgColor() {
    const QColor c = QColorDialog::getColor(scene_.customBgColor(), this, QStringLiteral("Custom Canvas Color"));
    if (c.isValid()) {
        scene_.setCustomBgColor(c);
        scene_.setBgMode(CanvasBgMode::CustomColor);
    }
}

// --- Shortcut & Menu Dispatch ---

void MainWindow::onShortcutAction(const QString& id) {
    if (id == "file.new") actionNewBoard();
    else if (id == "file.open") actionOpenBoard();
    else if (id == "file.import_images") actionImportImages(!settings_.data().embedImagesByDefault);
    else if (id == "file.save") actionSaveBoard(false);
    else if (id == "file.save_as") actionSaveBoard(true);
    else if (id == "file.export") actionExportImage();
    else if (id == "edit.undo") undo_.undo();
    else if (id == "edit.redo") undo_.redo();
    else if (id == "edit.copy") canvas_->copySelectionToClipboard();
    else if (id == "edit.paste") actionPaste();
    else if (id == "edit.duplicate") canvas_->duplicateSelection();
    else if (id == "edit.delete") canvas_->deleteSelection();
    else if (id == "edit.select_all") scene_.selectAll();
    else if (id == "edit.add_note") canvas_->addNoteAtCursor();
    else if (id == "edit.group") canvas_->groupSelection();
    else if (id == "edit.ungroup") canvas_->ungroupSelection();
    else if (id == "view.reset_camera") canvas_->resetCamera(settings_.data().smoothAnimations);
    else if (id == "view.fit_all") canvas_->fitAll(settings_.data().smoothAnimations);
    else if (id == "view.flip_board") canvas_->toggleFlipBoard();
    else if (id == "view.global_grayscale") canvas_->toggleGlobalGrayscale();
    else if (id == "view.cycle_bg") canvas_->cycleBgMode();
    else if (id == "view.cycle_grid") canvas_->cycleGridMode();
    else if (id == "view.cycle_comp_grid") canvas_->cycleCompGrid();
    else if (id == "view.toggle_handles") canvas_->toggleTransformHandles();
    else if (id == "view.command_palette" || id == "view.command_palette2") onOpenCommandPalette();
    else if (id == "view.fullscreen") isFullScreen() ? showNormal() : showFullScreen();
    else if (id == "view.reload_theme") {
        themeEngine_.reloadNow();
        canvas_->showToast(QStringLiteral("Theme: %1").arg(themeEngine_.activeSourceDescription()));
    }
    else if (id == "view.preferences") actionOpenPreferences();
    else if (id == "item.flip_h") canvas_->flipSelection(true);
    else if (id == "item.flip_v") canvas_->flipSelection(false);
    else if (id == "item.grayscale") canvas_->toggleSelectionGrayscale();
    else if (id == "item.reset_transform") canvas_->resetSelectionTransform();
    else if (id == "item.reset_crop") canvas_->resetSelectionCrop();
    else if (id == "item.lock") canvas_->toggleSelectionLock();
    else if (id == "item.bring_front") canvas_->bringSelectionToFront();
    else if (id == "item.send_back") canvas_->sendSelectionToBack();
    else if (id == "item.nearest_filter") canvas_->toggleSelectionNearest();
    else if (id == "pack.optimal") canvas_->applyArrange(ArrangeMode::OptimalPack);
    else if (id == "pack.by_name") canvas_->applyArrange(ArrangeMode::ByName);
    else if (id == "pack.by_addition") canvas_->applyArrange(ArrangeMode::ByAddition);
    else if (id == "pack.grid") canvas_->applyArrange(ArrangeMode::Grid);
    else if (id == "pack.stack") canvas_->applyArrange(ArrangeMode::Stack);
    else if (id == "norm.height") canvas_->applyNormalize(NormalizeMode::Height);
    else if (id == "norm.width") canvas_->applyNormalize(NormalizeMode::Width);
    else if (id == "norm.size") canvas_->applyNormalize(NormalizeMode::Size);
    else if (id == "align.left") canvas_->applyAlign(AlignMode::Left);
    else if (id == "align.right") canvas_->applyAlign(AlignMode::Right);
    else if (id == "align.top") canvas_->applyAlign(AlignMode::Top);
    else if (id == "align.bottom") canvas_->applyAlign(AlignMode::Bottom);
    else if (id == "tool.eyedropper") canvas_->toggleEyedropper();
    else if (id == "tool.pen") canvas_->setMarkupTool(MarkupTool::Pen);
    else if (id == "tool.highlighter") canvas_->setMarkupTool(MarkupTool::Highlighter);
    else if (id == "tool.arrow") canvas_->setMarkupTool(MarkupTool::Arrow);
    else if (id == "anim.toggle_play") canvas_->toggleAnimPlaySelection();
    else if (id == "anim.step_next") canvas_->stepAnimSelection(1);
    else if (id == "anim.step_prev") canvas_->stepAnimSelection(-1);
}

void MainWindow::onContextMenuRequested(const QPoint& globalPos) {
    ContextMenuCallbacks cb;
    cb.newBoard = [this]() { actionNewBoard(); };
    cb.openBoard = [this]() { actionOpenBoard(); };
    cb.importImagesEmbed = [this]() { actionImportImages(false); };
    cb.importImagesLinked = [this]() { actionImportImages(true); };
    cb.saveBoard = [this]() { actionSaveBoard(false); };
    cb.saveBoardAs = [this]() { actionSaveBoard(true); };
    cb.exportImage = [this]() { actionExportImage(); };
    cb.paste = [this]() { actionPaste(); };
    cb.copySelection = [this]() { canvas_->copySelectionToClipboard(); };
    cb.addNoteAtCursor = [this]() { canvas_->addNoteAtCursor(); };
    cb.openCommandPalette = [this]() { onOpenCommandPalette(); };
    cb.setBgMode = [this](CanvasBgMode m) { scene_.setBgMode(m); };
    cb.pickCustomBgColor = [this]() { actionPickCustomBgColor(); };
    cb.setBgOpacity = [this](float a) { scene_.setBgOpacity(a); };
    cb.setGridMode = [this](GridMode g) { scene_.setGridMode(g); };
    cb.toggleClickThrough = [this]() { setClickThrough(!clickThrough_); };
    cb.toggleCanvasLock = [this]() { scene_.setCanvasLocked(!scene_.canvasLocked()); };
    cb.toggleFullscreen = [this]() { isFullScreen() ? showNormal() : showFullScreen(); };
    cb.toggleFlipBoard = [this]() { canvas_->toggleFlipBoard(); };
    cb.toggleGlobalGrayscale = [this]() { canvas_->toggleGlobalGrayscale(); };
    cb.setCompGrid = [this](CompositionGrid g) { canvas_->setCompGrid(g); };
    cb.toggleEyedropper = [this]() { canvas_->toggleEyedropper(); };
    cb.setMarkupTool = [this](MarkupTool t) { canvas_->setMarkupTool(t); };
    cb.arrange = [this](ArrangeMode m) { canvas_->applyArrange(m); };
    cb.align = [this](AlignMode m) { canvas_->applyAlign(m); };
    cb.distribute = [this](DistributeMode m) { canvas_->applyDistribute(m); };
    cb.normalize = [this](NormalizeMode m) { canvas_->applyNormalize(m); };
    cb.toggleCropMode = [this]() { canvas_->toggleCropMode(); };
    cb.resetCrop = [this]() { canvas_->resetSelectionCrop(); };
    cb.flipSelH = [this]() { canvas_->flipSelection(true); };
    cb.flipSelV = [this]() { canvas_->flipSelection(false); };
    cb.toggleSelGrayscale = [this]() { canvas_->toggleSelectionGrayscale(); };
    cb.setSelOpacity = [this](float a) { canvas_->setSelectionOpacity(a); };
    cb.toggleSelNearest = [this]() { canvas_->toggleSelectionNearest(); };
    cb.toggleAnimPlay = [this]() { canvas_->toggleAnimPlaySelection(); };
    cb.bringFront = [this]() { canvas_->bringSelectionToFront(); };
    cb.sendBack = [this]() { canvas_->sendSelectionToBack(); };
    cb.groupSelection = [this]() { canvas_->groupSelection(); };
    cb.ungroupSelection = [this]() { canvas_->ungroupSelection(); };
    cb.toggleSelLock = [this]() { canvas_->toggleSelectionLock(); };
    cb.resetSelTransform = [this]() { canvas_->resetSelectionTransform(); };
    cb.duplicateSelection = [this]() { canvas_->duplicateSelection(); };
    cb.deleteSelection = [this]() { canvas_->deleteSelection(); };
    cb.fitAll = [this]() { canvas_->fitAll(settings_.data().smoothAnimations); };
    cb.reloadTheme = [this]() {
        themeEngine_.reloadNow();
        canvas_->showToast(QStringLiteral("Theme: %1").arg(themeEngine_.activeSourceDescription()));
    };
    cb.openPreferences = [this]() { actionOpenPreferences(); };

    ContextMenuBuilder::execAt(
        this, globalPos, scene_,
        canvas_->camera().flipBoardH(),
        canvas_->camera().globalGrayscale(),
        clickThrough_,
        canvas_->compGrid(),
        canvas_->markupTool(),
        themeEngine_.activeSourceDescription(),
        cb);
}

void MainWindow::onOpenCommandPalette() {
    std::vector<PaletteEntry> entries;
    auto addCmd = [&](const QString& cat, const QString& title, const QString& actionId, std::function<void()> fn) {
        const QString sc = actionId.isEmpty() ? QString() : settings_.shortcutFor(actionId).toString(QKeySequence::NativeText);
        entries.push_back({title, cat, sc, std::move(fn)});
    };

    // Actions
    addCmd("Layout", "Optimal Pack (MaxRects)", "pack.optimal", [this]() { canvas_->applyArrange(ArrangeMode::OptimalPack); });
    addCmd("Layout", "Arrange by Name", "pack.by_name", [this]() { canvas_->applyArrange(ArrangeMode::ByName); });
    addCmd("Layout", "Arrange by Addition", "pack.by_addition", [this]() { canvas_->applyArrange(ArrangeMode::ByAddition); });
    addCmd("Layout", "Arrange by Size", "", [this]() { canvas_->applyArrange(ArrangeMode::BySize); });
    addCmd("Layout", "Arrange Uniform Grid", "pack.grid", [this]() { canvas_->applyArrange(ArrangeMode::Grid); });
    addCmd("Layout", "Stack Selection", "pack.stack", [this]() { canvas_->applyArrange(ArrangeMode::Stack); });
    addCmd("Layout", "Normalize Height", "norm.height", [this]() { canvas_->applyNormalize(NormalizeMode::Height); });
    addCmd("Layout", "Normalize Width", "norm.width", [this]() { canvas_->applyNormalize(NormalizeMode::Width); });
    addCmd("Layout", "Normalize Size (Area)", "norm.size", [this]() { canvas_->applyNormalize(NormalizeMode::Size); });
    addCmd("Layout", "Align Left", "align.left", [this]() { canvas_->applyAlign(AlignMode::Left); });
    addCmd("Layout", "Align Right", "align.right", [this]() { canvas_->applyAlign(AlignMode::Right); });
    addCmd("Layout", "Align Top", "align.top", [this]() { canvas_->applyAlign(AlignMode::Top); });
    addCmd("Layout", "Align Bottom", "align.bottom", [this]() { canvas_->applyAlign(AlignMode::Bottom); });
    addCmd("Layout", "Distribute Horizontal", "", [this]() { canvas_->applyDistribute(DistributeMode::Horizontal); });
    addCmd("Layout", "Distribute Vertical", "", [this]() { canvas_->applyDistribute(DistributeMode::Vertical); });

    addCmd("Critique", "Color Picker / Eyedropper", "tool.eyedropper", [this]() { canvas_->toggleEyedropper(); });
    addCmd("Critique", "Flip Entire Board Horizontally", "view.flip_board", [this]() { canvas_->toggleFlipBoard(); });
    addCmd("Critique", "Toggle Global Grayscale Value Check", "view.global_grayscale", [this]() { canvas_->toggleGlobalGrayscale(); });
    addCmd("Critique", "Cycle Composition Grid (Thirds / Golden / 4x4)", "view.cycle_comp_grid", [this]() { canvas_->cycleCompGrid(); });

    addCmd("Markup", "Pen Tool", "tool.pen", [this]() { canvas_->setMarkupTool(MarkupTool::Pen); });
    addCmd("Markup", "Highlighter Tool", "tool.highlighter", [this]() { canvas_->setMarkupTool(MarkupTool::Highlighter); });
    addCmd("Markup", "Arrow Tool", "tool.arrow", [this]() { canvas_->setMarkupTool(MarkupTool::Arrow); });
    addCmd("Markup", "Rectangle Tool", "", [this]() { canvas_->setMarkupTool(MarkupTool::Rect); });

    addCmd("Canvas", "Cycle Background Mode (Theme / Neutral Gray / Transparent)", "view.cycle_bg", [this]() { canvas_->cycleBgMode(); });
    addCmd("Canvas", "Canvas Background: Follow System Theme", "", [this]() { scene_.setBgMode(CanvasBgMode::FollowTheme); });
    addCmd("Canvas", "Canvas Background: Neutral Mid-Gray", "", [this]() { scene_.setBgMode(CanvasBgMode::NeutralGray); });
    addCmd("Canvas", "Canvas Background: Transparent Overlay", "", [this]() { scene_.setBgMode(CanvasBgMode::Transparent); });
    addCmd("Canvas", "Canvas Background: Custom Color...", "", [this]() { actionPickCustomBgColor(); });
    addCmd("Canvas", "Cycle Background Grid (Dots / Lines / Off)", "view.cycle_grid", [this]() { canvas_->cycleGridMode(); });
    addCmd("Canvas", "Toggle Wayland Click-Through Tracing Mode", "", [this]() { setClickThrough(!clickThrough_); });
    addCmd("Canvas", "Toggle On-Canvas Transform Handles", "view.toggle_handles", [this]() { canvas_->toggleTransformHandles(); });
    addCmd("Canvas", "Fit Entire Board", "view.fit_all", [this]() { canvas_->fitAll(settings_.data().smoothAnimations); });
    addCmd("Canvas", "Reset Camera (100%)", "view.reset_camera", [this]() { canvas_->resetCamera(settings_.data().smoothAnimations); });

    addCmd("Edit", "Add Note at Cursor", "edit.add_note", [this]() { canvas_->addNoteAtCursor(); });
    addCmd("Edit", "Toggle Crop Mode", "", [this]() { canvas_->toggleCropMode(); });
    addCmd("Edit", "Group Selection", "edit.group", [this]() { canvas_->groupSelection(); });
    addCmd("Edit", "Ungroup Selection", "edit.ungroup", [this]() { canvas_->ungroupSelection(); });
    addCmd("Edit", "Duplicate Selection", "edit.duplicate", [this]() { canvas_->duplicateSelection(); });
    addCmd("Edit", "Copy Selection Image", "edit.copy", [this]() { canvas_->copySelectionToClipboard(); });
    addCmd("Edit", "Paste from Clipboard", "edit.paste", [this]() { actionPaste(); });

    addCmd("File", "New Board", "file.new", [this]() { actionNewBoard(); });
    addCmd("File", "Open Board (.pclone / .pur)...", "file.open", [this]() { actionOpenBoard(); });
    addCmd("File", "Import Images (Embed)...", "file.import_images", [this]() { actionImportImages(false); });
    addCmd("File", "Import Images (Linked)...", "", [this]() { actionImportImages(true); });
    addCmd("File", "Save Board", "file.save", [this]() { actionSaveBoard(false); });
    addCmd("File", "Save Board As...", "file.save_as", [this]() { actionSaveBoard(true); });
    addCmd("File", "Export Image...", "file.export", [this]() { actionExportImage(); });

    addCmd("Theme", QStringLiteral("Reload System Theme Now (%1)").arg(themeEngine_.activeSourceDescription()),
           "view.reload_theme", [this]() {
               themeEngine_.reloadNow();
               canvas_->showToast(QStringLiteral("Theme: %1").arg(themeEngine_.activeSourceDescription()));
           });
    addCmd("Settings", "Preferences, Keybindings & Live Theme Inspector...", "view.preferences",
           [this]() { actionOpenPreferences(); });

    // Jump to items / notes / groups on board
    for (const auto& item : scene_.items()) {
        if (item.type == ItemType::Stroke) continue;
        const ItemId id = item.id;
        QString cat = (item.type == ItemType::Note) ? QStringLiteral("Note")
                    : (item.type == ItemType::Group) ? QStringLiteral("Group")
                                                     : QStringLiteral("Image");
        QString title = !item.name.isEmpty() ? item.name : QStringLiteral("Item #%1").arg(id);
        if (item.type == ItemType::Note && !item.text.isEmpty()) {
            title = item.text.left(48).simplified();
        }
        entries.push_back({title, cat, {}, [this, id]() {
            canvas_->focusItem(id);
        }});
    }

    // Recent boards
    for (const QString& recent : settings_.data().recentBoards) {
        entries.push_back({QFileInfo(recent).fileName(), QStringLiteral("Recent"), {}, [this, recent]() {
            openBoardFile(recent);
        }});
    }

    palettePopup_->openWithEntries(std::move(entries), geometry());
}

} // namespace pureclone
