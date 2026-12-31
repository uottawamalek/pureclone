#include "SceneItem.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pureclone {

namespace {
double pointToSegmentDistSq(const QPointF& p, const QPointF& a, const QPointF& b) {
    const QPointF ab = b - a;
    const QPointF ap = p - a;
    const double lenSq = ab.x() * ab.x() + ab.y() * ab.y();
    if (lenSq <= 1e-12) {
        return ap.x() * ap.x() + ap.y() * ap.y();
    }
    const double t = std::clamp((ap.x() * ab.x() + ap.y() * ab.y()) / lenSq, 0.0, 1.0);
    const QPointF proj = a + ab * t;
    const QPointF d = p - proj;
    return d.x() * d.x() + d.y() * d.y();
}
} // namespace

QSizeF SceneItem::localSize() const {
    switch (type) {
    case ItemType::Image: {
        const double w = std::max(1.0, static_cast<double>(pixelSize.width()) * crop.width());
        const double h = std::max(1.0, static_cast<double>(pixelSize.height()) * crop.height());
        return {w, h};
    }
    case ItemType::Note:
        return {std::max(80.0, noteSize.width()), std::max(36.0, noteSize.height())};
    case ItemType::Group:
        return {std::max(120.0, groupSize.width()), std::max(60.0, groupSize.height())};
    case ItemType::Stroke: {
        if (strokePoints.empty()) {
            return {16.0, 16.0};
        }
        double minX = std::numeric_limits<double>::max();
        double maxX = std::numeric_limits<double>::lowest();
        double minY = std::numeric_limits<double>::max();
        double maxY = std::numeric_limits<double>::lowest();
        for (const auto& pt : strokePoints) {
            minX = std::min(minX, pt.pos.x());
            maxX = std::max(maxX, pt.pos.x());
            minY = std::min(minY, pt.pos.y());
            maxY = std::max(maxY, pt.pos.y());
        }
        const double pad = std::max(4.0, static_cast<double>(strokeWidth));
        return {std::max(8.0, (maxX - minX) + pad * 2.0),
                std::max(8.0, (maxY - minY) + pad * 2.0)};
    }
    }
    return {100.0, 100.0};
}

QRectF SceneItem::localRect() const {
    const QSizeF sz = localSize();
    return QRectF(-sz.width() * 0.5, -sz.height() * 0.5, sz.width(), sz.height());
}

std::array<QPointF, 4> SceneItem::worldCorners() const {
    const QRectF r = localRect();
    return {
        transform.toWorld(r.topLeft()),
        transform.toWorld(r.topRight()),
        transform.toWorld(r.bottomRight()),
        transform.toWorld(r.bottomLeft()),
    };
}

QRectF SceneItem::worldBounds() const {
    const auto c = worldCorners();
    double minX = c[0].x();
    double maxX = c[0].x();
    double minY = c[0].y();
    double maxY = c[0].y();
    for (int i = 1; i < 4; ++i) {
        minX = std::min(minX, c[i].x());
        maxX = std::max(maxX, c[i].x());
        minY = std::min(minY, c[i].y());
        maxY = std::max(maxY, c[i].y());
    }
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

bool SceneItem::hitTest(const QPointF& worldPt, double toleranceWorld) const {
    if (!visible) {
        return false;
    }
    const QPointF local = transform.toLocal(worldPt);
    const double avgScale = std::max(1e-6, 0.5 * (std::abs(transform.scaleX) + std::abs(transform.scaleY)));
    const double tolLocal = toleranceWorld / avgScale;

    if (type == ItemType::Stroke) {
        if (strokePoints.empty()) {
            return false;
        }
        const double hitR = std::max(6.0, static_cast<double>(strokeWidth) * 0.75) + tolLocal;
        const double hitR2 = hitR * hitR;

        if (strokeKind == MarkupTool::Rect && strokePoints.size() >= 2) {
            const QPointF a = strokePoints.front().pos;
            const QPointF b = strokePoints.back().pos;
            const QPointF p0{a.x(), a.y()};
            const QPointF p1{b.x(), a.y()};
            const QPointF p2{b.x(), b.y()};
            const QPointF p3{a.x(), b.y()};
            return pointToSegmentDistSq(local, p0, p1) <= hitR2
                || pointToSegmentDistSq(local, p1, p2) <= hitR2
                || pointToSegmentDistSq(local, p2, p3) <= hitR2
                || pointToSegmentDistSq(local, p3, p0) <= hitR2;
        }
        if (strokePoints.size() == 1) {
            const QPointF d = local - strokePoints[0].pos;
            return (d.x() * d.x() + d.y() * d.y()) <= hitR2;
        }
        for (size_t i = 1; i < strokePoints.size(); ++i) {
            if (pointToSegmentDistSq(local, strokePoints[i - 1].pos, strokePoints[i].pos) <= hitR2) {
                return true;
            }
        }
        return false;
    }

    QRectF r = localRect();
    if (tolLocal > 0.0) {
        r.adjust(-tolLocal, -tolLocal, tolLocal, tolLocal);
    }
    return r.contains(local);
}

void SceneItem::setStrokeFromWorldPoints(const std::vector<StrokePoint>& worldPts) {
    strokePoints.clear();
    if (worldPts.empty()) {
        return;
    }
    double minX = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double minY = std::numeric_limits<double>::max();
    double maxY = std::numeric_limits<double>::lowest();
    for (const auto& pt : worldPts) {
        minX = std::min(minX, pt.pos.x());
        maxX = std::max(maxX, pt.pos.x());
        minY = std::min(minY, pt.pos.y());
        maxY = std::max(maxY, pt.pos.y());
    }
    const QPointF center((minX + maxX) * 0.5, (minY + maxY) * 0.5);
    transform.pos = center;
    transform.scaleX = 1.0;
    transform.scaleY = 1.0;
    transform.rotationDeg = 0.0;
    strokePoints.reserve(worldPts.size());
    for (const auto& pt : worldPts) {
        strokePoints.push_back(StrokePoint{pt.pos - center, pt.pressure});
    }
}

SceneItem SceneItem::cloneWithId(ItemId newId) const {
    SceneItem copy = *this;
    copy.id = newId;
    copy.selected = false;
    return copy;
}

} // namespace pureclone
