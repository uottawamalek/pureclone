#include "Camera.h"

#include <algorithm>
#include <cmath>

namespace pureclone {

void Camera::setZoom(double z) {
    zoom_ = std::clamp(z, kMinZoom, kMaxZoom);
    animating_ = false;
}

CameraState Camera::state() const {
    return CameraState{center_, zoom_, flipBoardH_, globalGrayscale_};
}

void Camera::setState(const CameraState& s) {
    center_ = s.center;
    zoom_ = std::clamp(s.zoom, kMinZoom, kMaxZoom);
    flipBoardH_ = s.flipBoardH;
    globalGrayscale_ = s.globalGrayscale;
    animating_ = false;
}

QPointF Camera::worldToScreen(const QPointF& world, const QSizeF& viewportSize) const {
    const double halfW = viewportSize.width() * 0.5;
    const double halfH = viewportSize.height() * 0.5;
    const double dirX = flipBoardH_ ? -1.0 : 1.0;
    return {
        halfW + (world.x() - center_.x()) * zoom_ * dirX,
        halfH + (world.y() - center_.y()) * zoom_
    };
}

QPointF Camera::screenToWorld(const QPointF& screen, const QSizeF& viewportSize) const {
    const double halfW = viewportSize.width() * 0.5;
    const double halfH = viewportSize.height() * 0.5;
    const double dirX = flipBoardH_ ? -1.0 : 1.0;
    const double invZ = 1.0 / std::max(kMinZoom, zoom_);
    return {
        center_.x() + (screen.x() - halfW) * invZ * dirX,
        center_.y() + (screen.y() - halfH) * invZ
    };
}

QRectF Camera::visibleWorldRect(const QSizeF& viewportSize) const {
    const QPointF tl = screenToWorld({0.0, 0.0}, viewportSize);
    const QPointF br = screenToWorld({viewportSize.width(), viewportSize.height()}, viewportSize);
    return QRectF(tl, br).normalized();
}

void Camera::panByScreenDelta(const QPointF& screenDelta) {
    animating_ = false;
    const double dirX = flipBoardH_ ? -1.0 : 1.0;
    center_.rx() -= (screenDelta.x() / zoom_) * dirX;
    center_.ry() -= (screenDelta.y() / zoom_);
}

void Camera::zoomAtScreenPoint(double factor, const QPointF& screenPt, const QSizeF& viewportSize) {
    animating_ = false;
    const QPointF worldBefore = screenToWorld(screenPt, viewportSize);
    zoom_ = std::clamp(zoom_ * factor, kMinZoom, kMaxZoom);
    const QPointF worldAfter = screenToWorld(screenPt, viewportSize);
    center_ += (worldBefore - worldAfter);
}

void Camera::fitRect(const QRectF& worldRect, const QSizeF& viewportSize,
                     double paddingPx, bool animate) {
    if (!worldRect.isValid() || worldRect.isEmpty() ||
        viewportSize.width() <= 1.0 || viewportSize.height() <= 1.0) {
        if (animate) {
            animateTo({0.0, 0.0}, 1.0);
        } else {
            center_ = {0.0, 0.0};
            zoom_ = 1.0;
        }
        return;
    }

    const double availW = std::max(32.0, viewportSize.width() - paddingPx * 2.0);
    const double availH = std::max(32.0, viewportSize.height() - paddingPx * 2.0);
    const double zx = availW / std::max(1.0, worldRect.width());
    const double zy = availH / std::max(1.0, worldRect.height());
    const double targetZ = std::clamp(std::min(zx, zy), kMinZoom, kMaxZoom);
    const QPointF targetC = worldRect.center();

    if (animate) {
        animateTo(targetC, targetZ);
    } else {
        center_ = targetC;
        zoom_ = targetZ;
        animating_ = false;
    }
}

void Camera::animateTo(const QPointF& targetCenter, double targetZoom, double durationMs) {
    animStartCenter_ = center_;
    animStartZoom_ = zoom_;
    animTargetCenter_ = targetCenter;
    animTargetZoom_ = std::clamp(targetZoom, kMinZoom, kMaxZoom);
    animDurationMs_ = std::max(16.0, durationMs);
    animTimer_.restart();
    animating_ = true;
}

bool Camera::tickAnimation() {
    if (!animating_) return false;
    const double elapsed = static_cast<double>(animTimer_.nsecsElapsed()) / 1e6;
    const double t = std::clamp(elapsed / animDurationMs_, 0.0, 1.0);
    // Smooth cubic ease-out
    const double ease = 1.0 - std::pow(1.0 - t, 3.0);

    center_ = animStartCenter_ + (animTargetCenter_ - animStartCenter_) * ease;
    // Interpolate zoom in log-space so zoom velocity feels perceptually constant
    const double logStart = std::log(std::max(kMinZoom, animStartZoom_));
    const double logEnd = std::log(std::max(kMinZoom, animTargetZoom_));
    zoom_ = std::exp(logStart + (logEnd - logStart) * ease);

    if (t >= 1.0) {
        center_ = animTargetCenter_;
        zoom_ = animTargetZoom_;
        animating_ = false;
        return false;
    }
    return true;
}

void Camera::savePreFocusState() {
    preFocusCenter_ = center_;
    preFocusZoom_ = zoom_;
    hasPreFocus_ = true;
}

void Camera::restorePreFocusState(bool animate) {
    if (!hasPreFocus_) return;
    hasPreFocus_ = false;
    if (animate) {
        animateTo(preFocusCenter_, preFocusZoom_);
    } else {
        center_ = preFocusCenter_;
        zoom_ = preFocusZoom_;
        animating_ = false;
    }
}

} // namespace pureclone
