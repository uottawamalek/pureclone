#pragma once

#include "core/BoardFormat.h"

#include <QElapsedTimer>
#include <QPointF>
#include <QRectF>
#include <QSizeF>

namespace pureclone {

class Camera {
public:
    static constexpr double kMinZoom = 0.005;
    static constexpr double kMaxZoom = 128.0;

    QPointF center() const { return center_; }
    double zoom() const { return zoom_; }
    bool flipBoardH() const { return flipBoardH_; }
    bool globalGrayscale() const { return globalGrayscale_; }

    void setCenter(const QPointF& c) { center_ = c; animating_ = false; }
    void setZoom(double z);
    void setFlipBoardH(bool f) { flipBoardH_ = f; }
    void setGlobalGrayscale(bool g) { globalGrayscale_ = g; }

    CameraState state() const;
    void setState(const CameraState& s);

    // Coordinate conversions (viewportSize in logical widget pixels)
    [[nodiscard]] QPointF worldToScreen(const QPointF& world, const QSizeF& viewportSize) const;
    [[nodiscard]] QPointF screenToWorld(const QPointF& screen, const QSizeF& viewportSize) const;
    [[nodiscard]] QRectF visibleWorldRect(const QSizeF& viewportSize) const;

    // Interactive camera controls
    void panByScreenDelta(const QPointF& screenDelta);
    void zoomAtScreenPoint(double factor, const QPointF& screenPt, const QSizeF& viewportSize);

    // Fit a world bounding box into the viewport
    void fitRect(const QRectF& worldRect, const QSizeF& viewportSize,
                 double paddingPx = 48.0, bool animate = true);
    void animateTo(const QPointF& targetCenter, double targetZoom, double durationMs = 190.0);

    // Advance animation; returns true while still animating
    bool tickAnimation();
    [[nodiscard]] bool isAnimating() const { return animating_; }

    // Space-key focus toggle memory
    void savePreFocusState();
    [[nodiscard]] bool hasPreFocusState() const { return hasPreFocus_; }
    void restorePreFocusState(bool animate = true);
    void clearPreFocusState() { hasPreFocus_ = false; }

private:
    QPointF center_{0.0, 0.0};
    double zoom_ = 1.0;
    bool flipBoardH_ = false;
    bool globalGrayscale_ = false;

    // Smooth camera animation
    bool animating_ = false;
    QPointF animStartCenter_;
    QPointF animTargetCenter_;
    double animStartZoom_ = 1.0;
    double animTargetZoom_ = 1.0;
    double animDurationMs_ = 190.0;
    QElapsedTimer animTimer_;

    // Focus restore state (PureRef Space toggle)
    bool hasPreFocus_ = false;
    QPointF preFocusCenter_;
    double preFocusZoom_ = 1.0;
};

} // namespace pureclone
