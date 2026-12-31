#include "CanvasWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QGuiApplication>
#include <QImageReader>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace pureclone {

namespace {

double angleBetweenDeg(const QPointF& pivot, const QPointF& pt) {
    return qRadiansToDegrees(std::atan2(pt.y() - pivot.y(), pt.x() - pivot.x()));
}

} // namespace

CanvasWidget::CanvasWidget(Scene& scene,
                           MediaStore& media,
                           UndoStack& undo,
                           SettingsManager& settings,
                           QWidget* parent)
    : QOpenGLWidget(parent),
      scene_(scene),
      media_(media),
      undo_(undo),
      settings_(settings),
      texCache_(media, this) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAcceptDrops(true);
    setUpdateBehavior(QOpenGLWidget::NoPartialUpdate);
    setAttribute(Qt::WA_AlwaysStackOnTop, false);
    setAttribute(Qt::WA_TranslucentBackground, true);

    hud_ = new HudOverlay(this);
    hud_->setSceneAndCamera(&scene_, &camera_);
    noteEditor_ = new NoteEditorOverlay(this);

    connect(noteEditor_, &NoteEditorOverlay::editingCommitted, this,
            [this](ItemId noteId, const QString& newText) {
                auto* item = scene_.findItem(noteId);
                if (!item || item->type != ItemType::Note) return;
                if (item->text == newText) return;
                const QString oldText = item->text;
                const QString oldName = item->name;
                const QString newName = newText.left(32).simplified();
                undo_.push(std::make_unique<LambdaCommand>(
                    QStringLiteral("Edit Note"),
                    [this, noteId, newText, newName]() {
                        if (auto* it = scene_.findItem(noteId)) {
                            it->text = newText;
                            it->name = newName.isEmpty() ? QStringLiteral("Note") : newName;
                            it->noteRevision++;
                            scene_.notifyChanged();
                        }
                    },
                    [this, noteId, oldText, oldName]() {
                        if (auto* it = scene_.findItem(noteId)) {
                            it->text = oldText;
                            it->name = oldName;
                            it->noteRevision++;
                            scene_.notifyChanged();
                        }
                    }));
                setFocus();
                update();
            });

    connect(&scene_, &Scene::sceneChanged, this, [this]() {
        updateHudState();
        ensureTickActive();
        update();
    });
    connect(&scene_, &Scene::selectionChanged, this, [this]() {
        if (cropMode_) {
            const auto sel = scene_.selectedIds();
            if (sel.size() != 1 || sel.front() != cropTargetId_) {
                cropMode_ = false;
                cropTargetId_ = kInvalidItemId;
            }
        }
        updateHudState();
        update();
    });
    connect(&scene_, &Scene::visualSettingsChanged, this, [this]() {
        updateHudState();
        update();
    });
    connect(&texCache_, &TextureCache::textureReady, this, [this]() {
        ensureTickActive();
        update();
    });
    connect(&settings_, &SettingsManager::settingsChanged, this, [this]() {
        texCache_.setVramBudgetMB(settings_.data().vramBudgetMB);
        updateHudState();
        update();
    });

    texCache_.setVramBudgetMB(settings_.data().vramBudgetMB);

    tickTimer_.setInterval(16); // ~60-120Hz cadence only while actively animating/streaming
    connect(&tickTimer_, &QTimer::timeout, this, &CanvasWidget::onAnimTick);
    animClock_.start();
}

CanvasWidget::~CanvasWidget() {
    if (context()) {
        makeCurrent();
        texCache_.releaseAllGL(this);
        renderer_.release(this);
        doneCurrent();
    }
}

void CanvasWidget::initializeGL() {
    initializeOpenGLFunctions();
    texCache_.initializeGL(this);
    renderer_.initialize(this);
}

void CanvasWidget::resizeGL(int w, int h) {
    if (hud_) hud_->setGeometry(0, 0, w, h);
}

void CanvasWidget::paintGL() {
    if (!renderer_.isInitialized()) return;

    OverlayRenderState ov;
    ov.showTransformHandles = settings_.data().showTransformHandles && !eyedropperActive_ && markupTool_ == MarkupTool::None;
    ov.cropMode = cropMode_;
    ov.cropTargetId = cropTargetId_;
    ov.compGrid = compGrid_;
    ov.marqueeScreenRect = marqueeRect_;
    ov.activeStrokeWorld = activeStrokeWorld_;
    ov.activeStrokeTool = markupTool_;
    ov.activeStrokeWidth = activeStrokeWidth_;
    ov.activeStrokeColor = activeStrokeColor_;

    renderer_.render(this, scene_, camera_, texCache_, theme_,
                     QSizeF(width(), height()), float(devicePixelRatioF()), ov);

    if (texCache_.stats().pendingUploadCount > 0) {
        ensureTickActive();
    }
}

void CanvasWidget::setTheme(const ThemePalette& theme) {
    theme_ = theme;
    if (context() && isValid()) {
        makeCurrent();
        texCache_.invalidateNotes(this);
        doneCurrent();
    }
    hud_->setTheme(theme);
    updateStrokeToolStyle();
    update();
}

void CanvasWidget::setBoardMeta(const QString& boardName, bool dirty) {
    boardName_ = boardName;
    boardDirty_ = dirty;
    updateHudState();
}

void CanvasWidget::setClickThroughIndicator(bool on) {
    clickThroughIndicator_ = on;
    updateHudState();
}

void CanvasWidget::showToast(const QString& message, int durationMs) {
    hud_->showToast(message, durationMs);
}

void CanvasWidget::updateHudState() {
    HudState st;
    st.zoom = camera_.zoom();
    st.totalItems = scene_.itemCount();
    st.selectedCount = scene_.selectedCount();
    st.boardEmpty = scene_.isEmpty();
    st.flipBoardH = camera_.flipBoardH();
    st.globalGrayscale = camera_.globalGrayscale();
    st.cropMode = cropMode_;
    st.clickThrough = clickThroughIndicator_;
    st.canvasLocked = scene_.canvasLocked();
    st.bgMode = scene_.bgMode();
    st.bgOpacity = scene_.bgOpacity();
    st.compGrid = compGrid_;
    st.markupTool = markupTool_;
    st.boardName = boardName_;
    st.dirty = boardDirty_;
    st.showPills = settings_.data().showHudPills;
    st.eyedropperActive = eyedropperActive_;
    st.cursorPos = lastCursorScreen_;
    st.sampledColor = eyedropperColor_;
    st.loupePatch = eyedropperPatch_;
    hud_->setHudState(st);
}

void CanvasWidget::ensureTickActive() {
    if (!tickTimer_.isActive()) {
        animClock_.restart();
        tickTimer_.start();
    }
}

void CanvasWidget::onAnimTick() {
    const double dtMs = std::clamp(static_cast<double>(animClock_.nsecsElapsed()) / 1e6, 1.0, 100.0);
    animClock_.restart();

    bool needMore = false;
    if (camera_.tickAnimation()) {
        needMore = true;
    }

    bool hasPlayingAnim = false;
    for (const auto& it : scene_.items()) {
        if (it.type == ItemType::Image && it.isAnimated && it.animPlaying && it.visible) {
            hasPlayingAnim = true;
            break;
        }
    }
    if (hasPlayingAnim) {
        needMore = true;
        if (texCache_.advanceAnimations(scene_.itemsMutable(), dtMs)) {
            update();
        }
    }

    const auto st = texCache_.stats();
    if (st.pendingUploadCount > 0 || st.pendingDecodeCount > 0) {
        needMore = true;
    }

    if (camera_.isAnimating() || st.pendingUploadCount > 0) {
        updateHudState();
        update();
    }

    if (!needMore) {
        tickTimer_.stop();
    }
}

QPointF CanvasWidget::lastCursorWorldPos() const {
    const QPointF pt = (lastCursorScreen_.isNull() && width() > 0)
        ? QPointF(width() * 0.5, height() * 0.5)
        : lastCursorScreen_;
    return camera_.screenToWorld(pt, QSizeF(width(), height()));
}

// --- Handle hit-testing for laptop-friendly transform & crop controls ---

CanvasWidget::HandleHit CanvasWidget::hitTestHandles(const QPointF& screenPos, ItemId& outItemId) const {
    outItemId = kInvalidItemId;
    if (!settings_.data().showTransformHandles && !cropMode_) return HandleHit::None;
    const auto sel = scene_.selectedItems();
    if (sel.size() != 1) return HandleHit::None;
    const SceneItem* item = sel.front();
    if (item->locked || item->type == ItemType::Group) return HandleHit::None;

    const QSizeF vp(width(), height());
    const auto wc = item->worldCorners();
    std::array<QPointF, 4> sc;
    for (int i = 0; i < 4; ++i) sc[i] = camera_.worldToScreen(wc[i], vp);

    constexpr double kHitR = 11.0;
    auto nearPt = [&](const QPointF& p) {
        return std::hypot(screenPos.x() - p.x(), screenPos.y() - p.y()) <= kHitR;
    };

    const bool isCropping = (cropMode_ && item->id == cropTargetId_);
    if (!isCropping) {
        const QPointF topMid = (sc[0] + sc[1]) * 0.5;
        QPointF upDir = (sc[0] - sc[3]);
        const double len = std::hypot(upDir.x(), upDir.y());
        if (len > 1.0) {
            const QPointF rotNub = topMid + (upDir / len) * 24.0;
            if (nearPt(rotNub)) {
                outItemId = item->id;
                return HandleHit::RotateNub;
            }
        }
    }

    static constexpr HandleHit kCornerHits[4] = {
        HandleHit::CornerTL, HandleHit::CornerTR, HandleHit::CornerBR, HandleHit::CornerBL
    };
    for (int i = 0; i < 4; ++i) {
        if (nearPt(sc[i])) {
            outItemId = item->id;
            return kCornerHits[i];
        }
    }

    if (isCropping) {
        static constexpr HandleHit kEdgeHits[4] = {
            HandleHit::EdgeTop, HandleHit::EdgeRight, HandleHit::EdgeBottom, HandleHit::EdgeLeft
        };
        for (int i = 0; i < 4; ++i) {
            const QPointF mid = (sc[i] + sc[(i + 1) % 4]) * 0.5;
            if (nearPt(mid)) {
                outItemId = item->id;
                return kEdgeHits[i];
            }
        }
    }
    return HandleHit::None;
}

void CanvasWidget::updateHoverCursor(const QPointF& screenPos) {
    if (eyedropperActive_) {
        setCursor(Qt::CrossCursor);
        return;
    }
    if (markupTool_ != MarkupTool::None) {
        setCursor(Qt::CrossCursor);
        return;
    }
    if (spaceHeld_) {
        setCursor(dragKind_ == DragKind::Pan ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
        return;
    }
    ItemId hid = kInvalidItemId;
    const HandleHit hit = hitTestHandles(screenPos, hid);
    switch (hit) {
    case HandleHit::CornerTL:
    case HandleHit::CornerBR:
        setCursor(Qt::SizeFDiagCursor);
        return;
    case HandleHit::CornerTR:
    case HandleHit::CornerBL:
        setCursor(Qt::SizeBDiagCursor);
        return;
    case HandleHit::EdgeTop:
    case HandleHit::EdgeBottom:
        setCursor(Qt::SizeVerCursor);
        return;
    case HandleHit::EdgeLeft:
    case HandleHit::EdgeRight:
        setCursor(Qt::SizeHorCursor);
        return;
    case HandleHit::RotateNub:
        setCursor(Qt::PointingHandCursor);
        return;
    case HandleHit::None:
        unsetCursor();
        return;
    }
}

void CanvasWidget::sampleEyedropperAt(const QPointF& screenPos) {
    if (!context() || !isValid()) return;
    makeCurrent();
    const double dpr = devicePixelRatioF();
    const int px = static_cast<int>(std::round(screenPos.x() * dpr));
    const int py = static_cast<int>(std::round((height() - 1 - screenPos.y()) * dpr));
    constexpr int kPatch = 11;
    constexpr int kHalf = kPatch / 2;

    QImage patch(kPatch, kPatch, QImage::Format_RGBA8888);
    patch.fill(theme_.canvasBg);

    const int fbW = static_cast<int>(std::round(width() * dpr));
    const int fbH = static_cast<int>(std::round(height() * dpr));

    std::vector<uint8_t> buf(kPatch * kPatch * 4, 0);
    const int readX = std::clamp(px - kHalf, 0, std::max(0, fbW - kPatch));
    const int readY = std::clamp(py - kHalf, 0, std::max(0, fbH - kPatch));
    if (fbW >= kPatch && fbH >= kPatch) {
        glReadPixels(readX, readY, kPatch, kPatch, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
        for (int y = 0; y < kPatch; ++y) {
            const int srcY = (kPatch - 1 - y);
            for (int x = 0; x < kPatch; ++x) {
                const size_t idx = static_cast<size_t>((srcY * kPatch + x) * 4);
                const uint8_t a = buf[idx + 3];
                // Un-premultiply alpha for true sRGB color readout
                uint8_t r = buf[idx], g = buf[idx + 1], b = buf[idx + 2];
                if (a > 0 && a < 255) {
                    r = static_cast<uint8_t>(std::min(255, int(r) * 255 / a));
                    g = static_cast<uint8_t>(std::min(255, int(g) * 255 / a));
                    b = static_cast<uint8_t>(std::min(255, int(b) * 255 / a));
                }
                patch.setPixelColor(x, y, QColor(r, g, b, 255));
            }
        }
    }
    doneCurrent();

    const int cx = std::clamp(px - readX, 0, kPatch - 1);
    const int cy = std::clamp((kPatch - 1) - (py - readY), 0, kPatch - 1);
    eyedropperPatch_ = patch;
    eyedropperColor_ = patch.pixelColor(cx, cy);
    updateHudState();
}

// --- Native Wayland Touchpad Gestures ---

bool CanvasWidget::event(QEvent* ev) {
    if (ev->type() == QEvent::NativeGesture) {
        auto* nge = static_cast<QNativeGestureEvent*>(ev);
        const QPointF pos = nge->position();
        lastCursorScreen_ = pos;
        if (nge->gestureType() == Qt::ZoomNativeGesture) {
            const double factor = std::clamp(1.0 + nge->value() * settings_.data().zoomSensitivity, 0.25, 4.0);
            camera_.zoomAtScreenPoint(factor, pos, QSizeF(width(), height()));
            camera_.clearPreFocusState();
            hud_->pokeActivity();
            updateHudState();
            update();
            return true;
        }
        if (nge->gestureType() == Qt::PanNativeGesture) {
            camera_.panByScreenDelta(nge->delta() * settings_.data().touchpadPanSpeed);
            camera_.clearPreFocusState();
            hud_->pokeActivity();
            updateHudState();
            update();
            return true;
        }
    }
    return QOpenGLWidget::event(ev);
}

void CanvasWidget::wheelEvent(QWheelEvent* ev) {
    const QPointF pos = ev->position();
    lastCursorScreen_ = pos;
    const QPoint pixelD = ev->pixelDelta();
    const QPoint angleD = ev->angleDelta();

    // Alt+Scroll adjusts opacity of selected items (or canvas overlay opacity if none selected)
    if (ev->modifiers() & Qt::AltModifier) {
        const double dy = !pixelD.isNull() ? double(pixelD.y()) : double(angleD.y());
        const float step = (dy > 0.0) ? 0.06f : -0.06f;
        if (scene_.selectedCount() > 0 && !scene_.canvasLocked()) {
            float shown = 1.0f;
            for (auto* it : scene_.selectedItems()) {
                if (!it->locked) {
                    it->opacity = std::clamp(it->opacity + step, 0.08f, 1.0f);
                    shown = it->opacity;
                }
            }
            scene_.notifyChanged();
            showToast(QStringLiteral("Item Opacity: %1%").arg(int(std::round(shown * 100.0f))), 1000);
        } else {
            scene_.setBgOpacity(std::clamp(scene_.bgOpacity() + step, 0.08f, 1.0f));
            showToast(QStringLiteral("Canvas Opacity: %1%").arg(int(std::round(scene_.bgOpacity() * 100.0f))), 1000);
        }
        ev->accept();
        return;
    }

    // Ctrl+Scroll always zooms (standard Linux laptop touchpad pinch-fallback & mouse)
    if (ev->modifiers() & Qt::ControlModifier) {
        const double dy = !pixelD.isNull() ? double(pixelD.y()) * 2.5 : double(angleD.y());
        const double factor = std::pow(1.0016, dy * settings_.data().zoomSensitivity);
        camera_.zoomAtScreenPoint(factor, pos, QSizeF(width(), height()));
        camera_.clearPreFocusState();
        hud_->pokeActivity();
        updateHudState();
        update();
        ev->accept();
        return;
    }

    // Wayland touchpad two-finger scroll delivers smooth pixelDelta -> pan!
    const bool isTouchpad = !pixelD.isNull() &&
        (ev->source() == Qt::MouseEventSynthesizedBySystem || ev->phase() != Qt::NoScrollPhase);
    if (isTouchpad) {
        const double spd = settings_.data().touchpadPanSpeed;
        camera_.panByScreenDelta(QPointF(pixelD.x() * spd, pixelD.y() * spd));
        camera_.clearPreFocusState();
        hud_->pokeActivity();
        updateHudState();
        update();
        ev->accept();
        return;
    }

    // Discrete mouse wheel -> smooth zoom centered on cursor (PureRef behavior)
    if (!angleD.isNull()) {
        const double dy = double(angleD.y());
        const double factor = std::pow(1.0015, dy * settings_.data().zoomSensitivity);
        camera_.zoomAtScreenPoint(factor, pos, QSizeF(width(), height()));
        camera_.clearPreFocusState();
        hud_->pokeActivity();
        updateHudState();
        update();
        ev->accept();
    }
}

void CanvasWidget::mousePressEvent(QMouseEvent* ev) {
    setFocus();
    if (noteEditor_->isEditing()) {
        noteEditor_->finishEditing(true);
    }

    const QPointF pos = ev->position();
    const QSizeF vp(width(), height());
    const QPointF worldPos = camera_.screenToWorld(pos, vp);
    lastCursorScreen_ = pos;
    dragStartScreen_ = pos;
    dragPrevScreen_ = pos;
    dragStartWorld_ = worldPos;

    // 1. Eyedropper mode click
    if (eyedropperActive_) {
        if (ev->button() == Qt::RightButton) {
            setEyedropperActive(false);
            return;
        }
        if (ev->button() == Qt::LeftButton) {
            sampleEyedropperAt(pos);
            const QColor c = eyedropperColor_;
            QString copied;
            if (ev->modifiers() & Qt::ShiftModifier) {
                copied = QStringLiteral("rgb(%1, %2, %3)").arg(c.red()).arg(c.green()).arg(c.blue());
            } else if (ev->modifiers() & Qt::AltModifier) {
                copied = QStringLiteral("hsl(%1, %2%, %3%)")
                    .arg(std::max(0, c.hslHue()))
                    .arg(int(std::round(c.hslSaturationF() * 100.0)))
                    .arg(int(std::round(c.lightnessF() * 100.0)));
            } else {
                copied = c.name(QColor::HexRgb).toUpper();
            }
            if (auto* cb = QGuiApplication::clipboard()) {
                cb->setText(copied);
            }
            showToast(QStringLiteral("Copied %1").arg(copied));
            setEyedropperActive(false);
            return;
        }
    }

    // 2. Right-click -> Context menu
    if (ev->button() == Qt::RightButton) {
        if (markupTool_ != MarkupTool::None) {
            setMarkupTool(MarkupTool::None);
            return;
        }
        emit contextMenuRequested(ev->globalPosition().toPoint());
        return;
    }

    // 3. Middle mouse or Space+Left -> Pan
    if (ev->button() == Qt::MiddleButton || (ev->button() == Qt::LeftButton && spaceHeld_)) {
        dragKind_ = DragKind::Pan;
        if (spaceHeld_) spaceUsedForDrag_ = true;
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    // 4. PureRef Z+Left drag -> smooth Zoom
    if (ev->button() == Qt::LeftButton && zHeld_) {
        dragKind_ = DragKind::ZoomDrag;
        return;
    }

    // 5. Markup drawing tool
    if (ev->button() == Qt::LeftButton && markupTool_ != MarkupTool::None && !scene_.canvasLocked()) {
        dragKind_ = DragKind::DrawStroke;
        activeStrokeWorld_.clear();
        activeStrokeWorld_.push_back(StrokePoint{worldPos, 1.0f});
        activeStrokeWorld_.push_back(StrokePoint{worldPos, 1.0f});
        update();
        return;
    }

    if (ev->button() != Qt::LeftButton) return;

    // 6. On-canvas transform / crop handles
    if (!scene_.canvasLocked()) {
        ItemId handleItem = kInvalidItemId;
        const HandleHit h = hitTestHandles(pos, handleItem);
        if (h != HandleHit::None && handleItem != kInvalidItemId) {
            auto* item = scene_.findItem(handleItem);
            if (item) {
                activeHandle_ = h;
                activeHandleItem_ = handleItem;
                dragStartSnapshots_ = {{item->id, item->transform, item->crop}};
                dragPivotWorld_ = item->transform.pos;
                dragStartAngle_ = angleBetweenDeg(dragPivotWorld_, worldPos);
                dragStartDist_ = std::max(1.0, std::hypot(worldPos.x() - dragPivotWorld_.x(),
                                                          worldPos.y() - dragPivotWorld_.y()));
                if (cropMode_ && item->id == cropTargetId_) {
                    dragKind_ = DragKind::CropHandle;
                } else if (h == HandleHit::RotateNub) {
                    dragKind_ = DragKind::RotateItems;
                } else {
                    dragKind_ = DragKind::ScaleItems;
                }
                return;
            }
        }
    }

    // 7. PureRef chords on current selection: Ctrl+Alt+Left (scale), Ctrl+Left (rotate), C+Left (crop)
    if (!scene_.canvasLocked() && scene_.selectedCount() > 0) {
        const bool ctrl = ev->modifiers() & Qt::ControlModifier;
        const bool alt = ev->modifiers() & Qt::AltModifier;

        auto snapshotSel = [this]() {
            dragStartSnapshots_.clear();
            for (const auto* it : scene_.selectedItems()) {
                if (!it->locked) {
                    dragStartSnapshots_.push_back({it->id, it->transform, it->crop});
                }
            }
        };

        if (cHeld_ && scene_.selectedCount() == 1) {
            auto* item = scene_.selectedItems().front();
            if (item->type == ItemType::Image && !item->locked) {
                cropMode_ = true;
                cropTargetId_ = item->id;
                activeHandleItem_ = item->id;
                dragStartSnapshots_ = {{item->id, item->transform, item->crop}};
                // Pick nearest crop edge/corner automatically
                const QPointF loc = item->transform.toLocal(worldPos);
                const QSizeF lsz = item->localSize();
                const double nx = loc.x() / std::max(1.0, lsz.width() * 0.5);
                const double ny = loc.y() / std::max(1.0, lsz.height() * 0.5);
                if (std::abs(nx) > std::abs(ny)) {
                    activeHandle_ = (nx < 0) ? HandleHit::EdgeLeft : HandleHit::EdgeRight;
                } else {
                    activeHandle_ = (ny < 0) ? HandleHit::EdgeTop : HandleHit::EdgeBottom;
                }
                dragKind_ = DragKind::CropHandle;
                updateHudState();
                update();
                return;
            }
        }

        if (ctrl && alt) {
            snapshotSel();
            if (!dragStartSnapshots_.empty()) {
                dragPivotWorld_ = scene_.selectionBounds().center();
                dragStartDist_ = std::max(8.0, std::hypot(worldPos.x() - dragPivotWorld_.x(),
                                                          worldPos.y() - dragPivotWorld_.y()));
                dragKind_ = DragKind::ScaleItems;
                return;
            }
        }
        if (ctrl && !alt) {
            snapshotSel();
            if (!dragStartSnapshots_.empty()) {
                dragPivotWorld_ = scene_.selectionBounds().center();
                dragStartAngle_ = angleBetweenDeg(dragPivotWorld_, worldPos);
                dragKind_ = DragKind::RotateItems;
                return;
            }
        }
    }

    // 8. Hit-test scene items (top-most first)
    const double tolWorld = 6.0 / std::max(0.05, camera_.zoom());
    const ItemId hitId = scene_.hitTest(worldPos, tolWorld, true, true);
    const bool shift = ev->modifiers() & Qt::ShiftModifier;

    if (hitId != kInvalidItemId) {
        const auto* hitItem = scene_.findItem(hitId);
        if (shift) {
            scene_.selectItem(hitId, true, true);
        } else if (hitItem && !hitItem->selected) {
            scene_.selectItem(hitId, false, false);
        }

        if (!scene_.canvasLocked()) {
            dragStartSnapshots_.clear();
            std::unordered_set<ItemId> added;
            for (const auto* it : scene_.selectedItems()) {
                if (it->locked) continue;
                if (added.insert(it->id).second) {
                    dragStartSnapshots_.push_back({it->id, it->transform, it->crop});
                }
                // Include children of selected groups so moving a group carries its children
                if (it->type == ItemType::Group) {
                    for (ItemId cid : scene_.childrenOf(it->id)) {
                        if (const auto* child = scene_.findItem(cid); child && !child->locked) {
                            if (added.insert(cid).second) {
                                dragStartSnapshots_.push_back({child->id, child->transform, child->crop});
                            }
                        }
                    }
                }
            }
            if (!dragStartSnapshots_.empty()) {
                dragKind_ = DragKind::MoveItems;
            }
        }
        update();
    } else {
        if (!shift) {
            scene_.clearSelection();
        }
        dragKind_ = DragKind::Marquee;
        marqueeRect_ = QRectF(pos, pos);
        update();
    }
}

void CanvasWidget::mouseMoveEvent(QMouseEvent* ev) {
    const QPointF pos = ev->position();
    const QSizeF vp(width(), height());
    const QPointF worldPos = camera_.screenToWorld(pos, vp);
    const QPointF deltaScreen = pos - dragPrevScreen_;
    lastCursorScreen_ = pos;

    if (eyedropperActive_) {
        sampleEyedropperAt(pos);
        return;
    }

    if (dragKind_ == DragKind::None) {
        updateHoverCursor(pos);
        return;
    }

    switch (dragKind_) {
    case DragKind::Pan:
        camera_.panByScreenDelta(deltaScreen);
        camera_.clearPreFocusState();
        hud_->pokeActivity();
        updateHudState();
        update();
        break;

    case DragKind::ZoomDrag: {
        const double factor = std::pow(1.006, -deltaScreen.y() * settings_.data().zoomSensitivity);
        camera_.zoomAtScreenPoint(factor, dragStartScreen_, vp);
        hud_->pokeActivity();
        updateHudState();
        update();
        break;
    }

    case DragKind::MoveItems: {
        const QPointF totalDelta = worldPos - dragStartWorld_;
        for (const auto& snap : dragStartSnapshots_) {
            if (auto* item = scene_.findItem(snap.id)) {
                item->transform.pos = snap.transform.pos + totalDelta;
            }
        }
        update();
        break;
    }

    case DragKind::RotateItems: {
        double deltaDeg = angleBetweenDeg(dragPivotWorld_, worldPos) - dragStartAngle_;
        if (ev->modifiers() & Qt::ShiftModifier) {
            deltaDeg = std::round(deltaDeg / 15.0) * 15.0;
        }
        const double rad = qDegreesToRadians(deltaDeg);
        const double c = std::cos(rad);
        const double s = std::sin(rad);
        for (const auto& snap : dragStartSnapshots_) {
            if (auto* item = scene_.findItem(snap.id)) {
                const QPointF rel = snap.transform.pos - dragPivotWorld_;
                item->transform.pos = dragPivotWorld_ + QPointF(rel.x() * c - rel.y() * s,
                                                                 rel.x() * s + rel.y() * c);
                item->transform.rotationDeg = std::fmod(snap.transform.rotationDeg + deltaDeg, 360.0);
            }
        }
        update();
        break;
    }

    case DragKind::ScaleItems: {
        const double dist = std::max(2.0, std::hypot(worldPos.x() - dragPivotWorld_.x(),
                                                     worldPos.y() - dragPivotWorld_.y()));
        const double ratio = std::clamp(dist / std::max(1.0, dragStartDist_), 0.02, 50.0);
        const bool freeAspect = (ev->modifiers() & Qt::ShiftModifier) && dragStartSnapshots_.size() == 1;

        for (const auto& snap : dragStartSnapshots_) {
            if (auto* item = scene_.findItem(snap.id)) {
                if (freeAspect) {
                    const QPointF locStart = snap.transform.toLocal(dragStartWorld_);
                    const QPointF locNow = snap.transform.toLocal(worldPos);
                    const double rx = (std::abs(locStart.x()) > 4.0)
                        ? std::clamp(std::abs(locNow.x() / locStart.x()), 0.05, 30.0) : ratio;
                    const double ry = (std::abs(locStart.y()) > 4.0)
                        ? std::clamp(std::abs(locNow.y() / locStart.y()), 0.05, 30.0) : ratio;
                    item->transform.scaleX = std::clamp(snap.transform.scaleX * rx, 0.01, 100.0);
                    item->transform.scaleY = std::clamp(snap.transform.scaleY * ry, 0.01, 100.0);
                } else {
                    const QPointF rel = snap.transform.pos - dragPivotWorld_;
                    item->transform.pos = dragPivotWorld_ + rel * ratio;
                    item->transform.scaleX = std::clamp(snap.transform.scaleX * ratio, 0.01, 100.0);
                    item->transform.scaleY = std::clamp(snap.transform.scaleY * ratio, 0.01, 100.0);
                }
            }
        }
        update();
        break;
    }

    case DragKind::CropHandle: {
        if (dragStartSnapshots_.empty()) break;
        const auto& snap = dragStartSnapshots_.front();
        auto* item = scene_.findItem(snap.id);
        if (!item || item->type != ItemType::Image) break;

        // Convert world delta into item-local pixel space (accounting for rotation, scale, flip)
        const QPointF locStart = snap.transform.toLocal(dragStartWorld_);
        const QPointF locNow = snap.transform.toLocal(worldPos);
        const double dLocalX = locNow.x() - locStart.x();
        const double dLocalY = locNow.y() - locStart.y();

        const double pw = std::max(1.0, double(item->pixelSize.width()));
        const double ph = std::max(1.0, double(item->pixelSize.height()));
        const double du = (item->flipH ? -dLocalX : dLocalX) / pw;
        const double dv = (item->flipV ? -dLocalY : dLocalY) / ph;

        CropRect c = snap.crop;
        auto adjustLeft = [&]() { c.left = std::clamp(snap.crop.left + du, 0.0, snap.crop.right - 0.02); };
        auto adjustRight = [&]() { c.right = std::clamp(snap.crop.right + du, snap.crop.left + 0.02, 1.0); };
        auto adjustTop = [&]() { c.top = std::clamp(snap.crop.top + dv, 0.0, snap.crop.bottom - 0.02); };
        auto adjustBottom = [&]() { c.bottom = std::clamp(snap.crop.bottom + dv, snap.crop.top + 0.02, 1.0); };

        switch (activeHandle_) {
        case HandleHit::EdgeLeft:   adjustLeft(); break;
        case HandleHit::EdgeRight:  adjustRight(); break;
        case HandleHit::EdgeTop:    adjustTop(); break;
        case HandleHit::EdgeBottom: adjustBottom(); break;
        case HandleHit::CornerTL:   adjustLeft(); adjustTop(); break;
        case HandleHit::CornerTR:   adjustRight(); adjustTop(); break;
        case HandleHit::CornerBR:   adjustRight(); adjustBottom(); break;
        case HandleHit::CornerBL:   adjustLeft(); adjustBottom(); break;
        default: break;
        }
        c.clamp();

        // Anchor the uncropped pixels in world space by shifting pos by the crop-center offset
        const double oldCenterU = 0.5 * (snap.crop.left + snap.crop.right);
        const double oldCenterV = 0.5 * (snap.crop.top + snap.crop.bottom);
        const double newCenterU = 0.5 * (c.left + c.right);
        const double newCenterV = 0.5 * (c.top + c.bottom);
        const double shiftLocalX = (newCenterU - oldCenterU) * pw * (item->flipH ? -1.0 : 1.0);
        const double shiftLocalY = (newCenterV - oldCenterV) * ph * (item->flipV ? -1.0 : 1.0);

        item->crop = c;
        item->transform.pos = snap.transform.toWorld({shiftLocalX, shiftLocalY});
        update();
        break;
    }

    case DragKind::Marquee: {
        marqueeRect_ = QRectF(dragStartScreen_, pos);
        const QRectF rNorm = marqueeRect_->normalized();
        const QPointF w0 = camera_.screenToWorld(rNorm.topLeft(), vp);
        const QPointF w1 = camera_.screenToWorld(rNorm.bottomRight(), vp);
        const auto hits = scene_.queryRect(QRectF(w0, w1).normalized(), false);
        scene_.selectItems(hits, (ev->modifiers() & Qt::ShiftModifier) != 0);
        update();
        break;
    }

    case DragKind::DrawStroke: {
        if (markupTool_ == MarkupTool::Arrow || markupTool_ == MarkupTool::Rect) {
            if (activeStrokeWorld_.size() >= 2) {
                activeStrokeWorld_.back().pos = worldPos;
            }
        } else {
            const double minDist = 2.0 / std::max(0.1, camera_.zoom());
            if (activeStrokeWorld_.empty() ||
                std::hypot(worldPos.x() - activeStrokeWorld_.back().pos.x(),
                           worldPos.y() - activeStrokeWorld_.back().pos.y()) >= minDist) {
                activeStrokeWorld_.push_back(StrokePoint{worldPos, 1.0f});
            }
        }
        update();
        break;
    }

    case DragKind::None:
        break;
    }

    dragPrevScreen_ = pos;
}

void CanvasWidget::mouseReleaseEvent(QMouseEvent* ev) {
    if (dragKind_ == DragKind::DrawStroke) {
        if (activeStrokeWorld_.size() >= 2) {
            SceneItem stroke;
            stroke.id = scene_.allocateId();
            stroke.type = ItemType::Stroke;
            stroke.strokeKind = markupTool_;
            stroke.strokeWidth = activeStrokeWidth_;
            stroke.strokeColor = activeStrokeColor_;
            stroke.name = QStringLiteral("Markup");
            stroke.zIndex = scene_.nextTopZ();
            stroke.setStrokeFromWorldPoints(activeStrokeWorld_);
            const ItemId sid = stroke.id;
            undo_.push(std::make_unique<LambdaCommand>(
                QStringLiteral("Draw Markup"),
                [this, stroke]() { scene_.addItem(stroke); },
                [this, sid]() { scene_.removeItem(sid); }));
        }
        activeStrokeWorld_.clear();
    } else if (dragKind_ == DragKind::MoveItems ||
               dragKind_ == DragKind::RotateItems ||
               dragKind_ == DragKind::ScaleItems ||
               dragKind_ == DragKind::CropHandle) {
        commitDragUndo();
    }

    marqueeRect_.reset();
    dragKind_ = DragKind::None;
    activeHandle_ = HandleHit::None;
    activeHandleItem_ = kInvalidItemId;
    dragStartSnapshots_.clear();
    updateHoverCursor(ev->position());
    update();
}

void CanvasWidget::commitDragUndo() {
    if (dragStartSnapshots_.empty()) return;

    std::vector<ItemFullSnapshot> before = dragStartSnapshots_;
    std::vector<ItemFullSnapshot> after;
    after.reserve(before.size());
    bool anyChanged = false;

    for (const auto& b : before) {
        if (const auto* item = scene_.findItem(b.id)) {
            after.push_back({b.id, item->transform, item->crop});
            if (!(item->transform == b.transform) || !(item->crop == b.crop)) {
                anyChanged = true;
            }
        }
    }
    if (!anyChanged) return;

    QString label = QStringLiteral("Transform");
    if (dragKind_ == DragKind::MoveItems) label = QStringLiteral("Move");
    else if (dragKind_ == DragKind::RotateItems) label = QStringLiteral("Rotate");
    else if (dragKind_ == DragKind::ScaleItems) label = QStringLiteral("Scale");
    else if (dragKind_ == DragKind::CropHandle) label = QStringLiteral("Crop");

    undo_.push(std::make_unique<LambdaCommand>(
        label,
        [this, after]() {
            for (const auto& s : after) {
                if (auto* it = scene_.findItem(s.id)) {
                    it->transform = s.transform;
                    it->crop = s.crop;
                }
            }
            scene_.notifyChanged();
        },
        [this, before]() {
            for (const auto& s : before) {
                if (auto* it = scene_.findItem(s.id)) {
                    it->transform = s.transform;
                    it->crop = s.crop;
                }
            }
            scene_.notifyChanged();
        }), false /* already applied live */);
}

void CanvasWidget::mouseDoubleClickEvent(QMouseEvent* ev) {
    if (ev->button() != Qt::LeftButton || eyedropperActive_) return;
    const QPointF worldPos = camera_.screenToWorld(ev->position(), QSizeF(width(), height()));
    const ItemId hitId = scene_.hitTest(worldPos, 6.0 / std::max(0.05, camera_.zoom()), true, true);
    if (hitId == kInvalidItemId) {
        fitAll(settings_.data().smoothAnimations);
        return;
    }
    auto* item = scene_.findItem(hitId);
    if (!item) return;

    if (item->type == ItemType::Note && !item->locked && !scene_.canvasLocked()) {
        beginNoteEdit(hitId);
    } else if (item->type == ItemType::Group) {
        item->collapsed = !item->collapsed;
        scene_.notifyChanged();
        showToast(item->collapsed ? QStringLiteral("Collapsed group") : QStringLiteral("Expanded group"));
    } else if (item->type == ItemType::Image) {
        scene_.selectItem(hitId, false, false);
        toggleFocusSelection();
    }
}

void CanvasWidget::beginNoteEdit(ItemId noteId) {
    const auto* note = scene_.findItem(noteId);
    if (!note || note->type != ItemType::Note) return;

    const QSizeF vp(width(), height());
    const QRectF wb = note->worldBounds();
    const QPointF tl = camera_.worldToScreen(wb.topLeft(), vp);
    const QPointF br = camera_.worldToScreen(wb.bottomRight(), vp);
    const QRect screenRect(QPoint(int(tl.x()), int(tl.y())),
                           QPoint(int(br.x()), int(br.y())));
    const double scaledFont = note->fontSize * note->transform.scaleY * camera_.zoom();
    noteEditor_->beginEditing(noteId, note->text, screenRect.normalized(), scaledFont,
                              theme_, note->useThemeColors, note->customBgColor, note->customTextColor);
}

void CanvasWidget::keyPressEvent(QKeyEvent* ev) {
    if (noteEditor_->isEditing()) {
        QOpenGLWidget::keyPressEvent(ev);
        return;
    }

    if (ev->key() == Qt::Key_Escape) {
        if (eyedropperActive_) { setEyedropperActive(false); return; }
        if (cropMode_) { cropMode_ = false; cropTargetId_ = kInvalidItemId; updateHudState(); update(); return; }
        if (markupTool_ != MarkupTool::None) { setMarkupTool(MarkupTool::None); return; }
        scene_.clearSelection();
        return;
    }
    if (ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter) {
        if (cropMode_) {
            cropMode_ = false;
            cropTargetId_ = kInvalidItemId;
            updateHudState();
            update();
            return;
        }
    }

    // Track hold chords for PureRef & laptop ergonomics
    if (ev->key() == Qt::Key_Space && !ev->isAutoRepeat() && ev->modifiers() == Qt::NoModifier) {
        spaceHeld_ = true;
        spaceUsedForDrag_ = false;
        setCursor(Qt::OpenHandCursor);
        return;
    }
    if (ev->key() == Qt::Key_Z && !ev->isAutoRepeat() && ev->modifiers() == Qt::NoModifier) {
        zHeld_ = true;
        return;
    }
    if (ev->key() == Qt::Key_C && !ev->isAutoRepeat() && ev->modifiers() == Qt::NoModifier) {
        cHeld_ = true;
        toggleCropMode();
        return;
    }

    // Zoom +/- keys
    if (ev->key() == Qt::Key_Plus || ev->key() == Qt::Key_Equal) {
        camera_.zoomAtScreenPoint(1.2, QPointF(width() * 0.5, height() * 0.5), QSizeF(width(), height()));
        hud_->pokeActivity();
        updateHudState();
        update();
        return;
    }
    if (ev->key() == Qt::Key_Minus) {
        camera_.zoomAtScreenPoint(1.0 / 1.2, QPointF(width() * 0.5, height() * 0.5), QSizeF(width(), height()));
        hud_->pokeActivity();
        updateHudState();
        update();
        return;
    }

    // Match customizable keymap
    const QKeySequence pressed(ev->key() | ev->modifiers().toInt());
    for (const auto& [actionId, seqStr] : settings_.data().keymap) {
        if (actionId == QStringLiteral("view.focus_selection")) continue; // handled on Space tap release
        if (!seqStr.isEmpty() && QKeySequence(seqStr).matches(pressed) == QKeySequence::ExactMatch) {
            emit shortcutActionTriggered(actionId);
            return;
        }
    }

    QOpenGLWidget::keyPressEvent(ev);
}

void CanvasWidget::keyReleaseEvent(QKeyEvent* ev) {
    if (ev->key() == Qt::Key_Space && !ev->isAutoRepeat()) {
        const bool wasTap = spaceHeld_ && !spaceUsedForDrag_;
        spaceHeld_ = false;
        spaceUsedForDrag_ = false;
        updateHoverCursor(lastCursorScreen_);
        if (wasTap) {
            toggleFocusSelection();
        }
        return;
    }
    if (ev->key() == Qt::Key_Z && !ev->isAutoRepeat()) {
        zHeld_ = false;
        return;
    }
    if (ev->key() == Qt::Key_C && !ev->isAutoRepeat()) {
        cHeld_ = false;
        return;
    }
    QOpenGLWidget::keyReleaseEvent(ev);
}

// --- Drag & Drop (Files, Folders, Boards, Browser Images/URLs) ---

void CanvasWidget::dragEnterEvent(QDragEnterEvent* ev) {
    const QMimeData* md = ev->mimeData();
    if (md->hasUrls() || md->hasImage() || md->hasHtml() || md->hasText()) {
        ev->acceptProposedAction();
    }
}

void CanvasWidget::dragMoveEvent(QDragMoveEvent* ev) {
    ev->acceptProposedAction();
}

void CanvasWidget::dropEvent(QDropEvent* ev) {
    const QMimeData* md = ev->mimeData();
    const QPointF worldPos = camera_.screenToWorld(ev->position(), QSizeF(width(), height()));

    if (md->hasUrls()) {
        QStringList localPaths;
        QList<QUrl> remoteUrls;
        for (const QUrl& u : md->urls()) {
            if (u.isLocalFile()) {
                localPaths.append(u.toLocalFile());
            } else if (u.scheme().startsWith(QStringLiteral("http"))) {
                remoteUrls.append(u);
            }
        }
        if (!localPaths.isEmpty()) emit filesDropped(localPaths, worldPos);
        if (!remoteUrls.isEmpty()) emit urlsDropped(remoteUrls, worldPos);
        ev->acceptProposedAction();
        return;
    }

    if (md->hasImage()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (!img.isNull()) {
            emit imageDropped(img, worldPos);
            ev->acceptProposedAction();
            return;
        }
    }

    if (md->hasHtml()) {
        static const QRegularExpression imgSrcRe(QStringLiteral(R"(<img[^>]+src=["']([^"']+)["'])"),
                                                 QRegularExpression::CaseInsensitiveOption);
        const auto m = imgSrcRe.match(md->html());
        if (m.hasMatch()) {
            const QUrl u(m.captured(1));
            if (u.isValid() && u.scheme().startsWith(QStringLiteral("http"))) {
                emit urlsDropped({u}, worldPos);
                ev->acceptProposedAction();
                return;
            }
        }
    }

    if (md->hasText()) {
        const QString txt = md->text().trimmed();
        const QUrl u(txt);
        if (u.isValid() && u.scheme().startsWith(QStringLiteral("http"))) {
            emit urlsDropped({u}, worldPos);
        } else if (!txt.isEmpty()) {
            addNoteAt(worldPos, txt, false);
        }
        ev->acceptProposedAction();
    }
}

// --- Public Command & Manipulation Actions ---

void CanvasWidget::toggleFocusSelection() {
    if (camera_.hasPreFocusState()) {
        camera_.restorePreFocusState(settings_.data().smoothAnimations);
        ensureTickActive();
        hud_->pokeActivity();
        updateHudState();
        update();
        return;
    }
    QRectF target = scene_.selectedCount() > 0 ? scene_.selectionBounds() : scene_.sceneBounds();
    if (!target.isValid() || target.isEmpty()) return;
    camera_.savePreFocusState();
    camera_.fitRect(target, QSizeF(width(), height()), 36.0, settings_.data().smoothAnimations);
    ensureTickActive();
    hud_->pokeActivity();
    updateHudState();
    update();
}

void CanvasWidget::focusItem(ItemId id) {
    const auto* it = scene_.findItem(id);
    if (!it) return;
    scene_.selectItem(id, false, false);
    camera_.fitRect(it->worldBounds(), QSizeF(width(), height()), 64.0,
                    settings_.data().smoothAnimations);
    ensureTickActive();
    hud_->pokeActivity();
    updateHudState();
    update();
}

void CanvasWidget::fitAll(bool animate) {
    camera_.clearPreFocusState();
    camera_.fitRect(scene_.sceneBounds(), QSizeF(width(), height()), 48.0, animate);
    ensureTickActive();
    hud_->pokeActivity();
    updateHudState();
    update();
}

void CanvasWidget::resetCamera(bool animate) {
    camera_.clearPreFocusState();
    if (animate) {
        camera_.animateTo({0.0, 0.0}, 1.0);
        ensureTickActive();
    } else {
        camera_.setCenter({0.0, 0.0});
        camera_.setZoom(1.0);
    }
    hud_->pokeActivity();
    updateHudState();
    update();
}

void CanvasWidget::toggleFlipBoard() {
    camera_.setFlipBoardH(!camera_.flipBoardH());
    showToast(camera_.flipBoardH() ? QStringLiteral("Board Flipped Horizontally")
                                   : QStringLiteral("Board Flip Off"));
    updateHudState();
    update();
}

void CanvasWidget::toggleGlobalGrayscale() {
    camera_.setGlobalGrayscale(!camera_.globalGrayscale());
    showToast(camera_.globalGrayscale() ? QStringLiteral("Global Value Check (Grayscale)")
                                        : QStringLiteral("Full Color Restored"));
    updateHudState();
    update();
}

void CanvasWidget::cycleBgMode() {
    const int next = (static_cast<int>(scene_.bgMode()) + 1) % 3; // FollowTheme -> NeutralGray -> Transparent
    const auto mode = static_cast<CanvasBgMode>(next);
    scene_.setBgMode(mode);
    switch (mode) {
    case CanvasBgMode::FollowTheme: showToast(QStringLiteral("Canvas: Follow System Theme")); break;
    case CanvasBgMode::NeutralGray: showToast(QStringLiteral("Canvas: Neutral Mid-Gray")); break;
    case CanvasBgMode::Transparent: showToast(QStringLiteral("Canvas: Transparent Overlay")); break;
    case CanvasBgMode::CustomColor: showToast(QStringLiteral("Canvas: Custom Color")); break;
    }
}

void CanvasWidget::cycleGridMode() {
    const int next = (static_cast<int>(scene_.gridMode()) + 1) % 3;
    const auto mode = static_cast<GridMode>(next);
    scene_.setGridMode(mode);
    switch (mode) {
    case GridMode::None:  showToast(QStringLiteral("Grid: Off")); break;
    case GridMode::Dots:  showToast(QStringLiteral("Grid: Dots")); break;
    case GridMode::Lines: showToast(QStringLiteral("Grid: Lines")); break;
    }
}

void CanvasWidget::setCompGrid(CompositionGrid g) {
    compGrid_ = g;
    updateHudState();
    update();
}

void CanvasWidget::cycleCompGrid() {
    const int next = (static_cast<int>(compGrid_) + 1) % 5;
    compGrid_ = static_cast<CompositionGrid>(next);
    static const char* kNames[] = {"Off", "Rule of Thirds", "Golden Ratio", "Center Cross", "4×4 Grid"};
    showToast(QStringLiteral("Composition Grid: %1").arg(QString::fromUtf8(kNames[next])));
    updateHudState();
    update();
}

void CanvasWidget::toggleCropMode() {
    if (cropMode_) {
        cropMode_ = false;
        cropTargetId_ = kInvalidItemId;
        showToast(QStringLiteral("Crop Mode Off"));
    } else {
        const auto sel = scene_.selectedItems();
        if (sel.size() == 1 && sel.front()->type == ItemType::Image && !sel.front()->locked) {
            cropMode_ = true;
            cropTargetId_ = sel.front()->id;
            showToast(QStringLiteral("Crop Mode — drag handles (Enter/Esc to finish)"));
        } else {
            showToast(QStringLiteral("Select a single unlocked image to crop"));
        }
    }
    updateHudState();
    update();
}

void CanvasWidget::setEyedropperActive(bool on) {
    eyedropperActive_ = on;
    if (on) {
        markupTool_ = MarkupTool::None;
        sampleEyedropperAt(lastCursorScreen_);
        setCursor(Qt::CrossCursor);
    } else {
        updateHoverCursor(lastCursorScreen_);
    }
    updateHudState();
    update();
}

void CanvasWidget::toggleEyedropper() {
    setEyedropperActive(!eyedropperActive_);
}

void CanvasWidget::updateStrokeToolStyle() {
    switch (markupTool_) {
    case MarkupTool::Highlighter:
        activeStrokeWidth_ = 18.0f;
        activeStrokeColor_ = theme_.warning;
        activeStrokeColor_.setAlpha(115);
        break;
    case MarkupTool::Arrow:
    case MarkupTool::Rect:
        activeStrokeWidth_ = 3.5f;
        activeStrokeColor_ = theme_.accent;
        activeStrokeColor_.setAlpha(235);
        break;
    case MarkupTool::Pen:
    default:
        activeStrokeWidth_ = 4.0f;
        activeStrokeColor_ = theme_.danger;
        activeStrokeColor_.setAlpha(235);
        break;
    }
}

void CanvasWidget::setMarkupTool(MarkupTool tool) {
    markupTool_ = (markupTool_ == tool && tool != MarkupTool::None) ? MarkupTool::None : tool;
    if (markupTool_ != MarkupTool::None) {
        eyedropperActive_ = false;
        cropMode_ = false;
        updateStrokeToolStyle();
    }
    updateHoverCursor(lastCursorScreen_);
    updateHudState();
    update();
}

void CanvasWidget::toggleTransformHandles() {
    settings_.data().showTransformHandles = !settings_.data().showTransformHandles;
    settings_.save();
    showToast(settings_.data().showTransformHandles ? QStringLiteral("Transform Handles: Shown")
                                                    : QStringLiteral("Transform Handles: Hidden"));
    update();
}

void CanvasWidget::addNoteAt(const QPointF& worldPos, const QString& initialText, bool startEditing) {
    SceneItem note;
    note.id = scene_.allocateId();
    note.type = ItemType::Note;
    note.text = initialText;
    note.name = initialText.isEmpty() ? QStringLiteral("Note") : initialText.left(32).simplified();
    note.transform.pos = worldPos;
    note.transform.scaleX = 1.0 / std::clamp(camera_.zoom(), 0.25, 4.0);
    note.transform.scaleY = note.transform.scaleX;
    note.zIndex = scene_.nextTopZ();
    const ItemId nid = note.id;

    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Add Note"),
        [this, note]() {
            scene_.addItem(note);
            scene_.selectItem(note.id, false, false);
        },
        [this, nid]() { scene_.removeItem(nid); }));

    if (startEditing) {
        beginNoteEdit(nid);
    }
}

void CanvasWidget::addNoteAtCursor() {
    addNoteAt(lastCursorWorldPos(), {}, true);
}

void CanvasWidget::deleteSelection() {
    if (scene_.canvasLocked()) return;
    std::vector<ItemId> ids;
    for (const auto* it : scene_.selectedItems()) {
        if (!it->locked) ids.push_back(it->id);
    }
    if (ids.empty()) return;

    std::vector<SceneItem> removed;
    for (ItemId id : ids) {
        if (const auto* it = scene_.findItem(id)) removed.push_back(*it);
    }
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Delete"),
        [this, ids]() { scene_.removeItems(ids); },
        [this, removed]() { scene_.restoreItems(removed); }));
}

void CanvasWidget::duplicateSelection() {
    if (scene_.canvasLocked()) return;
    const auto sel = scene_.selectedItems();
    if (sel.empty()) return;

    std::vector<SceneItem> clones;
    std::vector<ItemId> cloneIds;
    const double offset = 28.0 / std::max(0.25, camera_.zoom());
    for (const auto* it : sel) {
        SceneItem c = it->cloneWithId(scene_.allocateId());
        c.transform.pos += QPointF(offset, offset);
        c.zIndex = scene_.nextTopZ() + static_cast<int64_t>(clones.size());
        c.selected = true;
        cloneIds.push_back(c.id);
        clones.push_back(std::move(c));
    }

    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Duplicate"),
        [this, clones, cloneIds]() {
            scene_.clearSelection();
            scene_.restoreItems(clones);
            scene_.selectItems(cloneIds, false);
        },
        [this, cloneIds]() { scene_.removeItems(cloneIds); }));
}

void CanvasWidget::resetSelectionTransform() {
    const auto ids = scene_.selectedIds();
    if (ids.empty()) return;
    const auto before = LayoutEngine::snapshot(scene_, ids);
    std::vector<ItemTransformSnapshot> after = before;
    for (auto& s : after) {
        s.transform.scaleX = 1.0;
        s.transform.scaleY = 1.0;
        s.transform.rotationDeg = 0.0;
    }
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Reset Transform"),
        [this, after]() { LayoutEngine::applySnapshot(scene_, after); },
        [this, before]() { LayoutEngine::applySnapshot(scene_, before); }));
}

void CanvasWidget::resetSelectionCrop() {
    std::vector<std::pair<ItemId, CropRect>> before;
    for (const auto* it : scene_.selectedItems()) {
        if (it->type == ItemType::Image && !it->locked && !it->crop.isDefault()) {
            before.emplace_back(it->id, it->crop);
        }
    }
    if (before.empty()) return;
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Reset Crop"),
        [this, before]() {
            for (const auto& [id, _] : before) {
                if (auto* it = scene_.findItem(id)) it->crop = CropRect{};
            }
            scene_.notifyChanged();
        },
        [this, before]() {
            for (const auto& [id, c] : before) {
                if (auto* it = scene_.findItem(id)) it->crop = c;
            }
            scene_.notifyChanged();
        }));
}

void CanvasWidget::flipSelection(bool horizontal) {
    const auto ids = scene_.selectedIds();
    if (ids.empty()) return;
    undo_.push(std::make_unique<LambdaCommand>(
        horizontal ? QStringLiteral("Flip Horizontal") : QStringLiteral("Flip Vertical"),
        [this, ids, horizontal]() {
            for (ItemId id : ids) {
                if (auto* it = scene_.findItem(id); it && !it->locked) {
                    if (horizontal) it->flipH = !it->flipH;
                    else it->flipV = !it->flipV;
                }
            }
            scene_.notifyChanged();
        },
        [this, ids, horizontal]() {
            for (ItemId id : ids) {
                if (auto* it = scene_.findItem(id); it && !it->locked) {
                    if (horizontal) it->flipH = !it->flipH;
                    else it->flipV = !it->flipV;
                }
            }
            scene_.notifyChanged();
        }));
}

void CanvasWidget::toggleSelectionGrayscale() {
    const auto ids = scene_.selectedIds();
    if (ids.empty()) return;
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Toggle Grayscale"),
        [this, ids]() {
            for (ItemId id : ids) {
                if (auto* it = scene_.findItem(id)) it->grayscale = !it->grayscale;
            }
            scene_.notifyChanged();
        },
        [this, ids]() {
            for (ItemId id : ids) {
                if (auto* it = scene_.findItem(id)) it->grayscale = !it->grayscale;
            }
            scene_.notifyChanged();
        }));
}

void CanvasWidget::setSelectionOpacity(float opacity) {
    std::vector<std::pair<ItemId, float>> before;
    for (const auto* it : scene_.selectedItems()) {
        before.emplace_back(it->id, it->opacity);
    }
    if (before.empty()) return;
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Set Opacity"),
        [this, before, opacity]() {
            for (const auto& [id, _] : before) {
                if (auto* it = scene_.findItem(id)) it->opacity = opacity;
            }
            scene_.notifyChanged();
        },
        [this, before]() {
            for (const auto& [id, op] : before) {
                if (auto* it = scene_.findItem(id)) it->opacity = op;
            }
            scene_.notifyChanged();
        }));
}

void CanvasWidget::toggleSelectionNearest() {
    bool anyNearest = false;
    for (auto* it : scene_.selectedItems()) {
        it->nearestFilter = !it->nearestFilter;
        anyNearest = anyNearest || it->nearestFilter;
    }
    if (scene_.selectedCount() > 0) {
        showToast(anyNearest ? QStringLiteral("Pixel-Crisp Nearest Scaling On")
                             : QStringLiteral("Smooth Mipmap Filtering On"));
        scene_.notifyChanged();
    }
}

void CanvasWidget::toggleSelectionLock() {
    bool anyLocked = false;
    for (auto* it : scene_.selectedItems()) {
        it->locked = !it->locked;
        anyLocked = anyLocked || it->locked;
    }
    if (scene_.selectedCount() > 0) {
        showToast(anyLocked ? QStringLiteral("Selection Locked") : QStringLiteral("Selection Unlocked"));
        scene_.notifyChanged();
    }
}

void CanvasWidget::toggleAnimPlaySelection() {
    bool toggled = false;
    bool playing = false;
    for (auto* it : scene_.selectedItems()) {
        if (it->type == ItemType::Image && it->isAnimated) {
            it->animPlaying = !it->animPlaying;
            playing = it->animPlaying;
            toggled = true;
        }
    }
    if (toggled) {
        showToast(playing ? QStringLiteral("Animation Playing") : QStringLiteral("Animation Paused"));
        ensureTickActive();
        update();
    }
}

void CanvasWidget::stepAnimSelection(int delta) {
    for (auto* it : scene_.selectedItems()) {
        if (it->type == ItemType::Image && it->isAnimated) {
            it->animPlaying = false;
            const auto tb = texCache_.acquireImage(*it, 256.0f, true);
            const int n = std::max(1, tb.animFrameCount);
            it->animFrameIndex = (it->animFrameIndex + delta + n) % n;
        }
    }
    update();
}

void CanvasWidget::bringSelectionToFront() {
    scene_.bringToFront(scene_.selectedIds());
}

void CanvasWidget::sendSelectionToBack() {
    scene_.sendToBack(scene_.selectedIds());
}

void CanvasWidget::groupSelection() {
    if (scene_.groupSelection() != kInvalidItemId) {
        showToast(QStringLiteral("Grouped selection"));
    }
}

void CanvasWidget::ungroupSelection() {
    scene_.ungroupSelection();
    showToast(QStringLiteral("Ungrouped"));
}

void CanvasWidget::applyArrange(ArrangeMode mode) {
    std::vector<ItemId> target = scene_.selectedIds();
    if (target.size() < 2) {
        for (const auto& it : scene_.items()) {
            if (it.type != ItemType::Group && !it.locked) target.push_back(it.id);
        }
    }
    if (target.size() < 2) return;
    const auto before = LayoutEngine::snapshot(scene_, target);
    const auto after = LayoutEngine::arrange(scene_, target, mode, 14.0);
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Arrange"),
        [this, after]() { LayoutEngine::applySnapshot(scene_, after); },
        [this, before]() { LayoutEngine::applySnapshot(scene_, before); }));
    showToast(QStringLiteral("Arranged %1 items").arg(target.size()));
}

void CanvasWidget::applyAlign(AlignMode mode) {
    const auto target = scene_.selectedIds();
    if (target.size() < 2) return;
    const auto before = LayoutEngine::snapshot(scene_, target);
    const auto after = LayoutEngine::align(scene_, target, mode);
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Align"),
        [this, after]() { LayoutEngine::applySnapshot(scene_, after); },
        [this, before]() { LayoutEngine::applySnapshot(scene_, before); }));
}

void CanvasWidget::applyDistribute(DistributeMode mode) {
    const auto target = scene_.selectedIds();
    if (target.size() < 3) return;
    const auto before = LayoutEngine::snapshot(scene_, target);
    const auto after = LayoutEngine::distribute(scene_, target, mode);
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Distribute"),
        [this, after]() { LayoutEngine::applySnapshot(scene_, after); },
        [this, before]() { LayoutEngine::applySnapshot(scene_, before); }));
}

void CanvasWidget::applyNormalize(NormalizeMode mode) {
    std::vector<ItemId> target = scene_.selectedIds();
    if (target.empty()) {
        for (const auto& it : scene_.items()) {
            if (it.type == ItemType::Image && !it.locked) target.push_back(it.id);
        }
    }
    if (target.empty()) return;
    const auto before = LayoutEngine::snapshot(scene_, target);
    const auto after = LayoutEngine::normalize(scene_, target, mode);
    undo_.push(std::make_unique<LambdaCommand>(
        QStringLiteral("Normalize"),
        [this, after]() { LayoutEngine::applySnapshot(scene_, after); },
        [this, before]() { LayoutEngine::applySnapshot(scene_, before); }));
    showToast(QStringLiteral("Normalized %1 items").arg(target.size()));
}

void CanvasWidget::copySelectionToClipboard() {
    auto* cb = QGuiApplication::clipboard();
    if (!cb) return;
    const auto sel = scene_.selectedItems();
    if (sel.empty()) return;

    if (sel.size() == 1 && sel.front()->type == ItemType::Note) {
        cb->setText(sel.front()->text);
        showToast(QStringLiteral("Copied note text"));
        return;
    }

    const QImage img = renderExportImage(true, 4096.0);
    if (!img.isNull()) {
        cb->setImage(img);
        showToast(QStringLiteral("Copied image to clipboard"));
    }
}

QImage CanvasWidget::renderExportImage(bool selectionOnly, double maxDim) const {
    const QRectF bounds = selectionOnly ? scene_.selectionBounds() : scene_.sceneBounds();
    if (!bounds.isValid() || bounds.isEmpty()) return {};

    const double pad = 16.0;
    const QRectF padded = bounds.adjusted(-pad, -pad, pad, pad);
    const double longest = std::max(padded.width(), padded.height());
    const double scale = (longest > maxDim) ? (maxDim / longest) : 1.0;

    const int outW = std::max(1, static_cast<int>(std::ceil(padded.width() * scale)));
    const int outH = std::max(1, static_cast<int>(std::ceil(padded.height() * scale)));
    QImage out(outW, outH, QImage::Format_RGBA8888);
    if (scene_.bgMode() == CanvasBgMode::Transparent) {
        out.fill(Qt::transparent);
    } else {
        out.fill(GlRenderer::resolveCanvasColor(scene_, theme_));
    }

    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.scale(scale, scale);
    p.translate(-padded.topLeft());

    for (const SceneItem* item : scene_.sortedForRender()) {
        if (selectionOnly && !item->selected) continue;
        p.save();
        p.setOpacity(item->opacity);
        p.translate(item->transform.pos);
        p.rotate(item->transform.rotationDeg);
        p.scale(item->transform.scaleX, item->transform.scaleY);

        if (item->type == ItemType::Image) {
            const QByteArray bytes = media_.readEncodedBytes(item->mediaHash, item->sourcePath);
            auto decoded = TextureCache::decodeEncodedMedia(item->mediaHash, bytes, 4096, item->isVector ? 2048 : 0);
            QImage src = !decoded.animFrames.empty() ? decoded.animFrames.front().rgba : decoded.fullRgba;
            if (!src.isNull()) {
                const QRect srcRect(
                    int(std::round(item->crop.left * src.width())),
                    int(std::round(item->crop.top * src.height())),
                    std::max(1, int(std::round(item->crop.width() * src.width()))),
                    std::max(1, int(std::round(item->crop.height() * src.height()))));
                QImage sub = src.copy(srcRect);
                if (item->flipH || item->flipV) {
                    sub = sub.flipped((item->flipH ? Qt::Horizontal : Qt::Orientations()) |
                                      (item->flipV ? Qt::Vertical : Qt::Orientations()));
                }
                if (item->grayscale || camera_.globalGrayscale()) {
                    sub = sub.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGBA8888);
                }
                p.drawImage(item->localRect(), sub);
            }
        } else if (item->type == ItemType::Note) {
            const QRectF r = item->localRect();
            const QColor bg = item->useThemeColors ? theme_.noteBg : item->customBgColor;
            const QColor fg = item->useThemeColors ? theme_.noteText : item->customTextColor;
            p.setBrush(bg);
            p.setPen(QPen(theme_.noteBorder, 1.5));
            p.drawRoundedRect(r, 10.0, 10.0);
            QFont f;
            f.setPointSizeF(item->fontSize);
            p.setFont(f);
            p.setPen(fg);
            p.drawText(r.adjusted(12, 12, -12, -12), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, item->text);
        } else if (item->type == ItemType::Stroke && item->strokePoints.size() >= 2) {
            QPen pen(item->strokeUseAccent ? theme_.accent : item->strokeColor, item->strokeWidth,
                     Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
            p.setPen(pen);
            for (size_t i = 1; i < item->strokePoints.size(); ++i) {
                p.drawLine(item->strokePoints[i - 1].pos, item->strokePoints[i].pos);
            }
        }
        p.restore();
    }
    return out;
}

} // namespace pureclone
