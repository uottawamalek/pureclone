#pragma once

#include "HudOverlay.h"
#include "NoteEditorOverlay.h"
#include "core/LayoutEngine.h"
#include "core/MediaStore.h"
#include "core/Scene.h"
#include "core/Settings.h"
#include "core/UndoStack.h"
#include "render/Camera.h"
#include "render/GlRenderer.h"
#include "render/TextureCache.h"

#include <QElapsedTimer>
#include <QImage>
#include <QOpenGLExtraFunctions>
#include <QOpenGLWidget>
#include <QTimer>
#include <QUrl>

#include <optional>
#include <vector>

namespace pureclone {

class CanvasWidget : public QOpenGLWidget, protected QOpenGLExtraFunctions {
    Q_OBJECT
public:
    CanvasWidget(Scene& scene,
                 MediaStore& media,
                 UndoStack& undo,
                 SettingsManager& settings,
                 QWidget* parent = nullptr);
    ~CanvasWidget() override;

    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }
    TextureCache& textureCache() { return texCache_; }
    const TextureCache& textureCache() const { return texCache_; }

    void setTheme(const ThemePalette& theme);
    void setBoardMeta(const QString& boardName, bool dirty);
    void setClickThroughIndicator(bool on);
    void showToast(const QString& message, int durationMs = 2200);

    // Interactive mode & action API
    void toggleFocusSelection();
    void focusItem(ItemId id);
    void fitAll(bool animate = true);
    void resetCamera(bool animate = true);
    void toggleFlipBoard();
    void toggleGlobalGrayscale();
    void cycleBgMode();
    void cycleGridMode();
    void setCompGrid(CompositionGrid g);
    void cycleCompGrid();
    void toggleCropMode();
    void setEyedropperActive(bool on);
    void toggleEyedropper();
    void setMarkupTool(MarkupTool tool);
    void toggleTransformHandles();

    // Scene edits wrapped in UndoStack
    void addNoteAt(const QPointF& worldPos, const QString& initialText = {}, bool startEditing = true);
    void addNoteAtCursor();
    void deleteSelection();
    void duplicateSelection();
    void resetSelectionTransform();
    void resetSelectionCrop();
    void flipSelection(bool horizontal);
    void toggleSelectionGrayscale();
    void setSelectionOpacity(float opacity);
    void toggleSelectionNearest();
    void toggleSelectionLock();
    void toggleAnimPlaySelection();
    void stepAnimSelection(int delta);
    void bringSelectionToFront();
    void sendSelectionToBack();
    void groupSelection();
    void ungroupSelection();

    void applyArrange(ArrangeMode mode);
    void applyAlign(AlignMode mode);
    void applyDistribute(DistributeMode mode);
    void applyNormalize(NormalizeMode mode);

    // Clipboard & Export
    void copySelectionToClipboard();
    [[nodiscard]] QImage renderExportImage(bool selectionOnly, double maxDim = 8192.0) const;

    [[nodiscard]] QPointF lastCursorWorldPos() const;
    [[nodiscard]] bool isCropMode() const { return cropMode_; }
    [[nodiscard]] bool isEyedropperActive() const { return eyedropperActive_; }
    [[nodiscard]] CompositionGrid compGrid() const { return compGrid_; }
    [[nodiscard]] MarkupTool markupTool() const { return markupTool_; }

signals:
    void contextMenuRequested(const QPoint& globalPos);
    void commandPaletteRequested();
    void filesDropped(const QStringList& paths, const QPointF& worldPos);
    void urlsDropped(const QList<QUrl>& urls, const QPointF& worldPos);
    void imageDropped(const QImage& img, const QPointF& worldPos);
    void shortcutActionTriggered(const QString& actionId);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

    bool event(QEvent* ev) override;
    void mousePressEvent(QMouseEvent* ev) override;
    void mouseMoveEvent(QMouseEvent* ev) override;
    void mouseReleaseEvent(QMouseEvent* ev) override;
    void mouseDoubleClickEvent(QMouseEvent* ev) override;
    void wheelEvent(QWheelEvent* ev) override;
    void keyPressEvent(QKeyEvent* ev) override;
    void keyReleaseEvent(QKeyEvent* ev) override;

    void dragEnterEvent(QDragEnterEvent* ev) override;
    void dragMoveEvent(QDragMoveEvent* ev) override;
    void dropEvent(QDropEvent* ev) override;

private:
    enum class DragKind {
        None,
        Pan,
        ZoomDrag,
        MoveItems,
        RotateItems,
        ScaleItems,
        CropHandle,
        Marquee,
        DrawStroke,
    };

    enum class HandleHit {
        None,
        CornerTL, CornerTR, CornerBR, CornerBL,
        EdgeTop, EdgeRight, EdgeBottom, EdgeLeft,
        RotateNub,
    };

    struct ItemFullSnapshot {
        ItemId id = kInvalidItemId;
        Transform2D transform;
        CropRect crop;
    };

    HandleHit hitTestHandles(const QPointF& screenPos, ItemId& outItemId) const;
    void updateHoverCursor(const QPointF& screenPos);
    void updateHudState();
    void ensureTickActive();
    void onAnimTick();
    void sampleEyedropperAt(const QPointF& screenPos);
    void beginNoteEdit(ItemId noteId);
    void commitDragUndo();
    void updateStrokeToolStyle();

    Scene& scene_;
    MediaStore& media_;
    UndoStack& undo_;
    SettingsManager& settings_;

    Camera camera_;
    TextureCache texCache_;
    GlRenderer renderer_;
    ThemePalette theme_;

    HudOverlay* hud_ = nullptr;
    NoteEditorOverlay* noteEditor_ = nullptr;
    QTimer tickTimer_;
    QElapsedTimer animClock_;

    // Modes & state
    bool cropMode_ = false;
    ItemId cropTargetId_ = kInvalidItemId;
    bool eyedropperActive_ = false;
    CompositionGrid compGrid_ = CompositionGrid::None;
    MarkupTool markupTool_ = MarkupTool::None;
    bool clickThroughIndicator_ = false;
    QString boardName_;
    bool boardDirty_ = false;

    // Input chords
    bool spaceHeld_ = false;
    bool spaceUsedForDrag_ = false;
    bool zHeld_ = false;
    bool cHeld_ = false;
    QPointF lastCursorScreen_{0.0, 0.0};

    // Active drag state
    DragKind dragKind_ = DragKind::None;
    HandleHit activeHandle_ = HandleHit::None;
    ItemId activeHandleItem_ = kInvalidItemId;
    QPointF dragStartScreen_;
    QPointF dragPrevScreen_;
    QPointF dragStartWorld_;
    QPointF dragPivotWorld_;
    double dragStartAngle_ = 0.0;
    double dragStartDist_ = 1.0;
    std::vector<ItemFullSnapshot> dragStartSnapshots_;
    std::optional<QRectF> marqueeRect_;

    // Active markup stroke
    std::vector<StrokePoint> activeStrokeWorld_;
    float activeStrokeWidth_ = 4.0f;
    QColor activeStrokeColor_{247, 118, 142, 235};

    // Eyedropper sampled state
    QColor eyedropperColor_{0, 0, 0};
    QImage eyedropperPatch_;
};

} // namespace pureclone
