#include "HudOverlay.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace pureclone {

HudOverlay::HudOverlay(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);

    toastTimer_.setSingleShot(true);
    connect(&toastTimer_, &QTimer::timeout, this, [this]() {
        toastMessage_.clear();
        update();
    });

    hudFadeTimer_.setSingleShot(true);
    connect(&hudFadeTimer_, &QTimer::timeout, this, [this]() {
        hudVisible_ = false;
        update();
    });
}

void HudOverlay::setTheme(const ThemePalette& theme) {
    theme_ = theme;
    update();
}

void HudOverlay::setHudState(const HudState& state) {
    state_ = state;
    update();
}

void HudOverlay::setSceneAndCamera(const Scene* scene, const Camera* camera) {
    scene_ = scene;
    camera_ = camera;
}

void HudOverlay::showToast(const QString& message, int durationMs) {
    toastMessage_ = message;
    toastTimer_.start(durationMs);
    update();
}

void HudOverlay::pokeActivity() {
    if (!state_.showPills) return;
    hudVisible_ = true;
    hudFadeTimer_.start(2600);
    update();
}

void HudOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QSizeF vp = size();

    // 1. Crisp Group header titles directly in world space
    if (scene_ && camera_) {
        const QRectF vis = camera_->visibleWorldRect(vp);
        QFont gf = font();
        gf.setPointSizeF(10.0);
        gf.setBold(true);
        p.setFont(gf);

        for (const auto& item : scene_->items()) {
            if (item.type != ItemType::Group || !item.visible) continue;
            if (!vis.intersects(item.worldBounds())) continue;

            const auto wc = item.worldCorners();
            const QPointF tl = camera_->worldToScreen(wc[0], vp);
            const QPointF tr = camera_->worldToScreen(wc[1], vp);
            const double screenW = std::hypot(tr.x() - tl.x(), tr.y() - tl.y());
            if (screenW < 45.0) continue;

            const QString label = item.collapsed
                ? QStringLiteral("▸ %1 (%2)").arg(item.name).arg(scene_->childrenOf(item.id).size())
                : QStringLiteral("▾ %1").arg(item.name);

            QColor pillBg = theme_.surfaceBg;
            pillBg.setAlpha(215);
            const QFontMetrics fm(gf);
            const int tw = std::min(int(screenW) - 16, fm.horizontalAdvance(label) + 16);
            if (tw < 24) continue;
            const QRectF r(tl.x() + 8.0, tl.y() + 6.0, tw, fm.height() + 6.0);

            QPainterPath path;
            path.addRoundedRect(r, 5.0, 5.0);
            p.fillPath(path, pillBg);
            p.setPen(theme_.textPrimary);
            p.drawText(r.adjusted(8, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       fm.elidedText(label, Qt::ElideRight, int(r.width() - 14)));
        }
    }

    // 2. Empty board subtle welcome guide
    if (state_.boardEmpty && !state_.eyedropperActive) {
        QFont titleF = font();
        titleF.setPointSizeF(16.0);
        titleF.setWeight(QFont::DemiBold);
        p.setFont(titleF);
        p.setPen(theme_.textSecondary);
        p.drawText(QRectF(0, vp.height() * 0.42, vp.width(), 34),
                   Qt::AlignHCenter | Qt::AlignVCenter,
                   QStringLiteral("Drop images, paste (Ctrl+V), or press Ctrl+P"));

        QFont subF = font();
        subF.setPointSizeF(10.0);
        p.setFont(subF);
        p.setPen(theme_.textMuted);
        p.drawText(QRectF(0, vp.height() * 0.42 + 36, vp.width(), 24),
                   Qt::AlignHCenter | Qt::AlignVCenter,
                   QStringLiteral("2-finger pan · Pinch zoom · Space focus · S eyedropper · Right-click menu"));
    }

    auto drawPill = [&](const QPointF& topLeft, const QString& text,
                        const QColor& bg, const QColor& fg, const QColor& border) -> QRectF {
        QFont pf = font();
        pf.setPointSizeF(9.5);
        pf.setWeight(QFont::Medium);
        p.setFont(pf);
        const QFontMetrics fm(pf);
        const QRectF r(topLeft.x(), topLeft.y(), fm.horizontalAdvance(text) + 18.0, fm.height() + 10.0);
        QPainterPath path;
        path.addRoundedRect(r, r.height() * 0.5, r.height() * 0.5);
        p.fillPath(path, bg);
        p.setPen(QPen(border, 1.0));
        p.drawPath(path);
        p.setPen(fg);
        p.drawText(r, Qt::AlignCenter, text);
        return r;
    };

    // 3. Persistent mode badges (top-right) ONLY when special modes are active
    QStringList badges;
    if (state_.clickThrough) badges << QStringLiteral("CLICK-THROUGH");
    if (state_.cropMode) badges << QStringLiteral("CROP (Enter/Esc)");
    if (state_.markupTool != MarkupTool::None) {
        switch (state_.markupTool) {
        case MarkupTool::Pen:         badges << QStringLiteral("PEN (Esc)"); break;
        case MarkupTool::Highlighter: badges << QStringLiteral("HIGHLIGHTER (Esc)"); break;
        case MarkupTool::Arrow:       badges << QStringLiteral("ARROW (Esc)"); break;
        case MarkupTool::Rect:        badges << QStringLiteral("BOX (Esc)"); break;
        case MarkupTool::None:        break;
        }
    }
    if (state_.flipBoardH) badges << QStringLiteral("FLIPPED H");
    if (state_.globalGrayscale) badges << QStringLiteral("VALUE CHECK");
    if (state_.canvasLocked) badges << QStringLiteral("LOCKED");
    if (state_.compGrid != CompositionGrid::None) {
        switch (state_.compGrid) {
        case CompositionGrid::RuleOfThirds: badges << QStringLiteral("1/3 GRID"); break;
        case CompositionGrid::GoldenRatio:  badges << QStringLiteral("GOLDEN"); break;
        case CompositionGrid::CenterCross:  badges << QStringLiteral("CROSS"); break;
        case CompositionGrid::Grid4x4:      badges << QStringLiteral("4×4 GRID"); break;
        case CompositionGrid::None:         break;
        }
    }

    if (!badges.isEmpty()) {
        double rx = vp.width() - 14.0;
        const double ry = 14.0;
        QFont pf = font();
        pf.setPointSizeF(9.0);
        pf.setWeight(QFont::DemiBold);
        const QFontMetrics fm(pf);
        for (const QString& b : badges) {
            const double w = fm.horizontalAdvance(b) + 18.0;
            rx -= w;
            QColor bg = theme_.accent;
            bg.setAlpha(225);
            drawPill({rx, ry}, b, bg, theme_.accentText, theme_.accent);
            rx -= 8.0;
        }
    }

    // 4. Auto-fading bottom-left status pill
    if (state_.showPills && (hudVisible_ || state_.selectedCount > 0)) {
        const int zoomPct = std::max(1, static_cast<int>(std::round(state_.zoom * 100.0)));
        QString info = QStringLiteral("%1%").arg(zoomPct);
        if (state_.selectedCount > 0) {
            info += QStringLiteral("  ·  %1 selected").arg(state_.selectedCount);
        } else if (state_.totalItems > 0) {
            info += QStringLiteral("  ·  %1 items").arg(state_.totalItems);
        }
        if (!state_.boardName.isEmpty()) {
            info += QStringLiteral("  ·  %1%2").arg(state_.boardName, state_.dirty ? QStringLiteral("*") : QString());
        }
        QColor bg = theme_.surfaceBg;
        bg.setAlpha(218);
        QFont pf = font();
        pf.setPointSizeF(9.5);
        const QFontMetrics fm(pf);
        const double h = fm.height() + 10.0;
        drawPill({14.0, vp.height() - h - 14.0}, info, bg, theme_.textPrimary, theme_.surfaceBorder);
    }

    // 5. Transient centered bottom toast notification
    if (!toastMessage_.isEmpty()) {
        QFont pf = font();
        pf.setPointSizeF(10.0);
        pf.setWeight(QFont::Medium);
        const QFontMetrics fm(pf);
        const double w = fm.horizontalAdvance(toastMessage_) + 26.0;
        const double h = fm.height() + 14.0;
        QColor bg = theme_.surfaceBg;
        bg.setAlpha(238);
        drawPill({(vp.width() - w) * 0.5, vp.height() - h - 18.0},
                 toastMessage_, bg, theme_.textPrimary, theme_.accent);
    }

    // 6. Eyedropper magnified loupe
    if (state_.eyedropperActive) {
        const double radius = 58.0;
        double lx = state_.cursorPos.x() + 78.0;
        double ly = state_.cursorPos.y() - 78.0;
        if (lx + radius + 14 > vp.width()) lx = state_.cursorPos.x() - 78.0;
        if (ly - radius - 14 < 0) ly = state_.cursorPos.y() + 78.0;
        const QPointF lc(lx, ly);

        // Loupe circular background & magnified pixels
        p.save();
        QPainterPath circle;
        circle.addEllipse(lc, radius, radius);
        p.setClipPath(circle);

        if (!state_.loupePatch.isNull()) {
            const int n = state_.loupePatch.width();
            const double cell = (radius * 2.0) / std::max(1, n);
            const double x0 = lc.x() - radius;
            const double y0 = lc.y() - radius;
            for (int py = 0; py < state_.loupePatch.height(); ++py) {
                for (int px = 0; px < state_.loupePatch.width(); ++px) {
                    p.fillRect(QRectF(x0 + px * cell, y0 + py * cell, cell + 0.5, cell + 0.5),
                               state_.loupePatch.pixelColor(px, py));
                }
            }
            // Subtle pixel grid + center target box
            p.setPen(QPen(QColor(255, 255, 255, 45), 0.75));
            for (int i = 1; i < n; ++i) {
                p.drawLine(QPointF(x0 + i * cell, y0), QPointF(x0 + i * cell, y0 + radius * 2.0));
                p.drawLine(QPointF(x0, y0 + i * cell), QPointF(x0 + radius * 2.0, y0 + i * cell));
            }
            const int mid = n / 2;
            p.setPen(QPen(Qt::black, 2.5));
            p.drawRect(QRectF(x0 + mid * cell, y0 + mid * cell, cell, cell));
            p.setPen(QPen(Qt::white, 1.25));
            p.drawRect(QRectF(x0 + mid * cell, y0 + mid * cell, cell, cell));
        } else {
            p.fillPath(circle, state_.sampledColor);
        }
        p.restore();

        // Outer color ring & crisp border
        p.setPen(QPen(state_.sampledColor, 6.0));
        p.drawEllipse(lc, radius + 2.0, radius + 2.0);
        p.setPen(QPen(theme_.surfaceBorder, 1.5));
        p.drawEllipse(lc, radius + 5.0, radius + 5.0);

        // Color readout pill below loupe
        const QColor c = state_.sampledColor;
        const QString hex = c.name(QColor::HexRgb).toUpper();
        const QString readout = QStringLiteral("%1  rgb(%2,%3,%4)")
            .arg(hex).arg(c.red()).arg(c.green()).arg(c.blue());
        QFont pf = font();
        pf.setPointSizeF(9.5);
        const QFontMetrics fm(pf);
        const double rw = fm.horizontalAdvance(readout) + 20.0;
        QColor bg = theme_.surfaceBg;
        bg.setAlpha(240);
        drawPill({std::clamp(lc.x() - rw * 0.5, 8.0, vp.width() - rw - 8.0), lc.y() + radius + 12.0},
                 readout, bg, theme_.textPrimary, theme_.accent);
    }
}

} // namespace pureclone
