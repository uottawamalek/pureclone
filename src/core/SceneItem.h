#pragma once

#include "Types.h"

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>

#include <array>
#include <memory>
#include <vector>

namespace pureclone {

struct SceneItem {
    ItemId id = kInvalidItemId;
    ItemType type = ItemType::Image;
    ItemId parentId = kInvalidItemId; // Optional GroupItem id

    Transform2D transform;
    int64_t zIndex = 0;
    float opacity = 1.0f;
    bool locked = false;
    bool visible = true;
    bool selected = false;

    QString name;
    QString comment;
    uint64_t addedOrder = 0;

    // --- ImageItem payload ---
    QString mediaHash;        // SHA-256 hex in MediaStore
    QString sourcePath;       // Original path or URL (also used if linked == true)
    bool linked = false;      // If true, board stores file path instead of embedding bytes
    QSize pixelSize{256, 256};
    CropRect crop;
    bool flipH = false;
    bool flipV = false;
    bool grayscale = false;
    bool nearestFilter = false; // Crisp pixel-art magnification toggle
    bool isAnimated = false;
    bool animPlaying = true;
    float animSpeed = 1.0f;
    int animFrameIndex = 0;
    double animElapsedMs = 0.0;
    bool isVector = false;    // SVG

    // --- NoteItem payload ---
    QString text;
    QSizeF noteSize{260.0, 120.0};
    double fontSize = 15.0;
    bool useThemeColors = true;
    QColor customBgColor;
    QColor customTextColor;
    uint64_t noteRevision = 1; // Bumped when note appearance changes for texture cache

    // --- GroupItem payload ---
    QSizeF groupSize{400.0, 300.0};
    bool collapsed = false;
    bool groupUseThemeColor = true;
    QColor groupCustomColor;

    // --- StrokeItem payload ---
    MarkupTool strokeKind = MarkupTool::Pen;
    std::vector<StrokePoint> strokePoints; // Stored in item-local coordinates
    float strokeWidth = 4.0f;
    QColor strokeColor{247, 118, 142, 235};
    bool strokeUseAccent = false;

    // Local half-dimensions (before transform scale/rotation)
    [[nodiscard]] QSizeF localSize() const;
    [[nodiscard]] QRectF localRect() const;

    // World-space oriented corners (TL, TR, BR, BL)
    [[nodiscard]] std::array<QPointF, 4> worldCorners() const;

    // Axis-aligned bounding box in world coordinates
    [[nodiscard]] QRectF worldBounds() const;

    // Precise hit-test in world coordinates (with optional tolerance in world units)
    [[nodiscard]] bool hitTest(const QPointF& worldPt, double toleranceWorld = 0.0) const;

    // Recompute local bounds + center for StrokeItem from raw world points
    void setStrokeFromWorldPoints(const std::vector<StrokePoint>& worldPts);

    [[nodiscard]] SceneItem cloneWithId(ItemId newId) const;
};

} // namespace pureclone
