#include "ContextMenu.h"

namespace pureclone {

void ContextMenuBuilder::execAt(QWidget* parent,
                                const QPoint& globalPos,
                                const Scene& scene,
                                bool flipBoardH,
                                bool globalGrayscale,
                                bool clickThrough,
                                CompositionGrid compGrid,
                                MarkupTool markupTool,
                                const QString& activeThemeDesc,
                                const ContextMenuCallbacks& cb) {
    QMenu menu(parent);
    const size_t selCount = scene.selectedCount();

    menu.addAction(QStringLiteral("Command Palette...\tCtrl+P"), cb.openCommandPalette);
    menu.addSeparator();

    // File submenu
    QMenu* fileMenu = menu.addMenu(QStringLiteral("Board / File"));
    fileMenu->addAction(QStringLiteral("New Board\tCtrl+Shift+N"), cb.newBoard);
    fileMenu->addAction(QStringLiteral("Open Board (.pclone / .pur)...\tCtrl+O"), cb.openBoard);
    fileMenu->addAction(QStringLiteral("Import Images (Embed)...\tCtrl+I"), cb.importImagesEmbed);
    fileMenu->addAction(QStringLiteral("Import Images (Linked)..."), cb.importImagesLinked);
    fileMenu->addSeparator();
    fileMenu->addAction(QStringLiteral("Save\tCtrl+S"), cb.saveBoard);
    fileMenu->addAction(QStringLiteral("Save As...\tCtrl+Shift+S"), cb.saveBoardAs);
    fileMenu->addAction(QStringLiteral("Export Scene / Selection...\tCtrl+E"), cb.exportImage);

    // Quick creation & clipboard
    menu.addAction(QStringLiteral("Paste\tCtrl+V"), cb.paste);
    menu.addAction(QStringLiteral("Add Note Here\tCtrl+N"), cb.addNoteAtCursor);
    menu.addSeparator();

    // Selection actions
    if (selCount > 0) {
        QMenu* selMenu = menu.addMenu(QStringLiteral("Selection (%1)").arg(selCount));
        selMenu->addAction(QStringLiteral("Copy Image\tCtrl+C"), cb.copySelection);
        selMenu->addAction(QStringLiteral("Duplicate\tCtrl+D"), cb.duplicateSelection);
        selMenu->addSeparator();
        selMenu->addAction(QStringLiteral("Crop Mode\tC"), cb.toggleCropMode);
        selMenu->addAction(QStringLiteral("Reset Crop\tCtrl+Shift+C"), cb.resetCrop);
        selMenu->addAction(QStringLiteral("Flip Horizontal\tAlt+Shift+Left"), cb.flipSelH);
        selMenu->addAction(QStringLiteral("Flip Vertical\tAlt+Shift+Up"), cb.flipSelV);
        selMenu->addAction(QStringLiteral("Toggle Grayscale\tAlt+G"), cb.toggleSelGrayscale);
        selMenu->addAction(QStringLiteral("Pixel-Crisp Scaling (Nearest)\tP"), cb.toggleSelNearest);

        QMenu* opMenu = selMenu->addMenu(QStringLiteral("Opacity"));
        for (int pct : {100, 85, 70, 50, 30, 15}) {
            opMenu->addAction(QStringLiteral("%1%").arg(pct), [cb, pct]() {
                if (cb.setSelOpacity) cb.setSelOpacity(float(pct) / 100.0f);
            });
        }

        selMenu->addSeparator();
        selMenu->addAction(QStringLiteral("Animation Play / Pause\tK"), cb.toggleAnimPlay);
        selMenu->addAction(QStringLiteral("Bring to Front\tUp"), cb.bringFront);
        selMenu->addAction(QStringLiteral("Send to Back\tDown"), cb.sendBack);
        selMenu->addAction(QStringLiteral("Group Selection\tCtrl+G"), cb.groupSelection);
        selMenu->addAction(QStringLiteral("Ungroup\tCtrl+Shift+G"), cb.ungroupSelection);
        selMenu->addAction(QStringLiteral("Lock / Unlock\tCtrl+L"), cb.toggleSelLock);
        selMenu->addAction(QStringLiteral("Reset Transform\tCtrl+R"), cb.resetSelTransform);
        selMenu->addSeparator();
        selMenu->addAction(QStringLiteral("Delete\tDel"), cb.deleteSelection);
    }

    // Images / Layout submenu
    QMenu* arrMenu = menu.addMenu(QStringLiteral("Arrange && Layout"));
    arrMenu->addAction(QStringLiteral("Optimal Pack\tCtrl+Shift+P"), [cb]() { cb.arrange(ArrangeMode::OptimalPack); });
    arrMenu->addAction(QStringLiteral("Arrange by Name\tCtrl+Alt+N"), [cb]() { cb.arrange(ArrangeMode::ByName); });
    arrMenu->addAction(QStringLiteral("Arrange by Addition\tCtrl+Alt+A"), [cb]() { cb.arrange(ArrangeMode::ByAddition); });
    arrMenu->addAction(QStringLiteral("Arrange by Size"), [cb]() { cb.arrange(ArrangeMode::BySize); });
    arrMenu->addAction(QStringLiteral("Arrange Grid\tCtrl+Alt+G"), [cb]() { cb.arrange(ArrangeMode::Grid); });
    arrMenu->addAction(QStringLiteral("Stack\tCtrl+Alt+S"), [cb]() { cb.arrange(ArrangeMode::Stack); });
    arrMenu->addSeparator();

    QMenu* alignMenu = arrMenu->addMenu(QStringLiteral("Align"));
    alignMenu->addAction(QStringLiteral("Left\tCtrl+Left"), [cb]() { cb.align(AlignMode::Left); });
    alignMenu->addAction(QStringLiteral("Right\tCtrl+Right"), [cb]() { cb.align(AlignMode::Right); });
    alignMenu->addAction(QStringLiteral("Top\tCtrl+Up"), [cb]() { cb.align(AlignMode::Top); });
    alignMenu->addAction(QStringLiteral("Bottom\tCtrl+Down"), [cb]() { cb.align(AlignMode::Bottom); });
    alignMenu->addAction(QStringLiteral("Center Horizontal"), [cb]() { cb.align(AlignMode::CenterH); });
    alignMenu->addAction(QStringLiteral("Center Vertical"), [cb]() { cb.align(AlignMode::CenterV); });

    QMenu* distMenu = arrMenu->addMenu(QStringLiteral("Distribute"));
    distMenu->addAction(QStringLiteral("Horizontal"), [cb]() { cb.distribute(DistributeMode::Horizontal); });
    distMenu->addAction(QStringLiteral("Vertical"), [cb]() { cb.distribute(DistributeMode::Vertical); });

    QMenu* normMenu = arrMenu->addMenu(QStringLiteral("Normalize"));
    normMenu->addAction(QStringLiteral("Height\tCtrl+Alt+Up"), [cb]() { cb.normalize(NormalizeMode::Height); });
    normMenu->addAction(QStringLiteral("Width\tCtrl+Alt+Right"), [cb]() { cb.normalize(NormalizeMode::Width); });
    normMenu->addAction(QStringLiteral("Size (Area)\tCtrl+Alt+Home"), [cb]() { cb.normalize(NormalizeMode::Size); });
    normMenu->addAction(QStringLiteral("Reset Scale to 100%"), [cb]() { cb.normalize(NormalizeMode::Scale); });

    // Artist & Markup Tools
    QMenu* toolsMenu = menu.addMenu(QStringLiteral("Critique && Markup"));
    toolsMenu->addAction(QStringLiteral("Color Picker / Eyedropper\tS"), cb.toggleEyedropper);
    auto* flipAct = toolsMenu->addAction(QStringLiteral("Flip Entire Board (H)\tH"), cb.toggleFlipBoard);
    flipAct->setCheckable(true);
    flipAct->setChecked(flipBoardH);
    auto* grayAct = toolsMenu->addAction(QStringLiteral("Global Grayscale Value Check\tG"), cb.toggleGlobalGrayscale);
    grayAct->setCheckable(true);
    grayAct->setChecked(globalGrayscale);

    QMenu* compMenu = toolsMenu->addMenu(QStringLiteral("Composition Grid"));
    auto addComp = [&](const QString& label, CompositionGrid g) {
        auto* a = compMenu->addAction(label, [cb, g]() { cb.setCompGrid(g); });
        a->setCheckable(true);
        a->setChecked(compGrid == g);
    };
    addComp(QStringLiteral("None"), CompositionGrid::None);
    addComp(QStringLiteral("Rule of Thirds"), CompositionGrid::RuleOfThirds);
    addComp(QStringLiteral("Golden Ratio"), CompositionGrid::GoldenRatio);
    addComp(QStringLiteral("Center Cross"), CompositionGrid::CenterCross);
    addComp(QStringLiteral("4×4 Grid"), CompositionGrid::Grid4x4);

    toolsMenu->addSeparator();
    auto addTool = [&](const QString& label, MarkupTool t) {
        auto* a = toolsMenu->addAction(label, [cb, t]() { cb.setMarkupTool(t); });
        a->setCheckable(true);
        a->setChecked(markupTool == t);
    };
    addTool(QStringLiteral("Pointer / Select\tEsc"), MarkupTool::None);
    addTool(QStringLiteral("Pen Markup\tD"), MarkupTool::Pen);
    addTool(QStringLiteral("Highlighter\tShift+D"), MarkupTool::Highlighter);
    addTool(QStringLiteral("Arrow\tA"), MarkupTool::Arrow);
    addTool(QStringLiteral("Rectangle"), MarkupTool::Rect);

    // Canvas & Window Mode
    QMenu* modeMenu = menu.addMenu(QStringLiteral("Canvas && Window"));
    QMenu* bgMenu = modeMenu->addMenu(QStringLiteral("Canvas Background"));
    auto addBg = [&](const QString& label, CanvasBgMode m) {
        auto* a = bgMenu->addAction(label, [cb, m]() { cb.setBgMode(m); });
        a->setCheckable(true);
        a->setChecked(scene.bgMode() == m);
    };
    addBg(QStringLiteral("Follow System Theme"), CanvasBgMode::FollowTheme);
    addBg(QStringLiteral("Neutral Mid-Gray (Color Critique)"), CanvasBgMode::NeutralGray);
    addBg(QStringLiteral("Transparent Overlay"), CanvasBgMode::Transparent);
    bgMenu->addAction(QStringLiteral("Custom Color..."), cb.pickCustomBgColor);

    QMenu* bgOpMenu = modeMenu->addMenu(QStringLiteral("Background Opacity"));
    for (int pct : {100, 90, 75, 55, 35, 15}) {
        bgOpMenu->addAction(QStringLiteral("%1%").arg(pct), [cb, pct]() {
            cb.setBgOpacity(float(pct) / 100.0f);
        });
    }

    QMenu* gridMenu = modeMenu->addMenu(QStringLiteral("Background Grid"));
    auto addGrid = [&](const QString& label, GridMode g) {
        auto* a = gridMenu->addAction(label, [cb, g]() { cb.setGridMode(g); });
        a->setCheckable(true);
        a->setChecked(scene.gridMode() == g);
    };
    addGrid(QStringLiteral("None"), GridMode::None);
    addGrid(QStringLiteral("Dots"), GridMode::Dots);
    addGrid(QStringLiteral("Lines"), GridMode::Lines);

    modeMenu->addSeparator();
    auto* ctAct = modeMenu->addAction(QStringLiteral("Click-Through Tracing Mode"), cb.toggleClickThrough);
    ctAct->setCheckable(true);
    ctAct->setChecked(clickThrough);
    auto* lkAct = modeMenu->addAction(QStringLiteral("Lock Canvas"), cb.toggleCanvasLock);
    lkAct->setCheckable(true);
    lkAct->setChecked(scene.canvasLocked());
    modeMenu->addAction(QStringLiteral("Fit Entire Board\tF"), cb.fitAll);
    modeMenu->addAction(QStringLiteral("Toggle Fullscreen\tF11"), cb.toggleFullscreen);

    menu.addSeparator();
    QMenu* themeMenu = menu.addMenu(QStringLiteral("Theme (%1)").arg(activeThemeDesc));
    themeMenu->addAction(QStringLiteral("Reload System Theme Now\tCtrl+Shift+T"), cb.reloadTheme);
    themeMenu->addAction(QStringLiteral("Theme Inspector && Preferences...\tCtrl+,"), cb.openPreferences);

    menu.exec(globalPos);
}

} // namespace pureclone
