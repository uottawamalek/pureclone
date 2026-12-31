#pragma once

#include "core/LayoutEngine.h"
#include "core/Scene.h"
#include "core/Types.h"

#include <QMenu>
#include <QPoint>
#include <QString>

#include <functional>

namespace pureclone {

struct ContextMenuCallbacks {
    std::function<void()> newBoard;
    std::function<void()> openBoard;
    std::function<void()> importImagesEmbed;
    std::function<void()> importImagesLinked;
    std::function<void()> saveBoard;
    std::function<void()> saveBoardAs;
    std::function<void()> exportImage;
    std::function<void()> paste;
    std::function<void()> copySelection;
    std::function<void()> addNoteAtCursor;
    std::function<void()> openCommandPalette;

    std::function<void(CanvasBgMode)> setBgMode;
    std::function<void()> pickCustomBgColor;
    std::function<void(float)> setBgOpacity;
    std::function<void(GridMode)> setGridMode;
    std::function<void()> toggleClickThrough;
    std::function<void()> toggleCanvasLock;
    std::function<void()> toggleFullscreen;

    std::function<void()> toggleFlipBoard;
    std::function<void()> toggleGlobalGrayscale;
    std::function<void(CompositionGrid)> setCompGrid;
    std::function<void()> toggleEyedropper;
    std::function<void(MarkupTool)> setMarkupTool;

    std::function<void(ArrangeMode)> arrange;
    std::function<void(AlignMode)> align;
    std::function<void(DistributeMode)> distribute;
    std::function<void(NormalizeMode)> normalize;

    std::function<void()> toggleCropMode;
    std::function<void()> resetCrop;
    std::function<void()> flipSelH;
    std::function<void()> flipSelV;
    std::function<void()> toggleSelGrayscale;
    std::function<void(float)> setSelOpacity;
    std::function<void()> toggleSelNearest;
    std::function<void()> toggleAnimPlay;
    std::function<void()> bringFront;
    std::function<void()> sendBack;
    std::function<void()> groupSelection;
    std::function<void()> ungroupSelection;
    std::function<void()> toggleSelLock;
    std::function<void()> resetSelTransform;
    std::function<void()> duplicateSelection;
    std::function<void()> deleteSelection;

    std::function<void()> fitAll;
    std::function<void()> reloadTheme;
    std::function<void()> openPreferences;
};

class ContextMenuBuilder {
public:
    static void execAt(QWidget* parent,
                       const QPoint& globalPos,
                       const Scene& scene,
                       bool flipBoardH,
                       bool globalGrayscale,
                       bool clickThrough,
                       CompositionGrid compGrid,
                       MarkupTool markupTool,
                       const QString& activeThemeDesc,
                       const ContextMenuCallbacks& cb);
};

} // namespace pureclone
