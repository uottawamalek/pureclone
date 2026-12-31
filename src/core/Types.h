#pragma once

#include <QColor>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QtMath>

#include <cmath>
#include <cstdint>
#include <vector>

namespace pureclone {

using ItemId = uint64_t;
constexpr ItemId kInvalidItemId = 0;

struct Transform2D {
    QPointF pos{0.0, 0.0};     // World-space center of the item
    double scaleX = 1.0;       // Always > 0 (flip is tracked separately)
    double scaleY = 1.0;       // Always > 0
    double rotationDeg = 0.0;  // Clockwise degrees in screen-Y-down world space

    [[nodiscard]] bool operator==(const Transform2D& o) const {
        return qFuzzyCompare(pos.x() + 1.0, o.pos.x() + 1.0)
            && qFuzzyCompare(pos.y() + 1.0, o.pos.y() + 1.0)
            && qFuzzyCompare(scaleX + 1.0, o.scaleX + 1.0)
            && qFuzzyCompare(scaleY + 1.0, o.scaleY + 1.0)
            && qFuzzyCompare(rotationDeg + 1.0, o.rotationDeg + 1.0);
    }

    [[nodiscard]] QPointF toWorld(const QPointF& local) const {
        const double rad = qDegreesToRadians(rotationDeg);
        const double c = std::cos(rad);
        const double s = std::sin(rad);
        const double sx = local.x() * scaleX;
        const double sy = local.y() * scaleY;
        return {
            pos.x() + sx * c - sy * s,
            pos.y() + sx * s + sy * c
        };
    }

    [[nodiscard]] QPointF toLocal(const QPointF& world) const {
        const double dx = world.x() - pos.x();
        const double dy = world.y() - pos.y();
        const double rad = qDegreesToRadians(-rotationDeg);
        const double c = std::cos(rad);
        const double s = std::sin(rad);
        const double rx = dx * c - dy * s;
        const double ry = dx * s + dy * c;
        const double invX = (std::abs(scaleX) > 1e-9) ? (1.0 / scaleX) : 1.0;
        const double invY = (std::abs(scaleY) > 1e-9) ? (1.0 / scaleY) : 1.0;
        return {rx * invX, ry * invY};
    }
};

// Normalized UV crop rectangle inside [0, 1] x [0, 1]
struct CropRect {
    double left = 0.0;
    double top = 0.0;
    double right = 1.0;
    double bottom = 1.0;

    [[nodiscard]] double width() const { return std::max(0.001, right - left); }
    [[nodiscard]] double height() const { return std::max(0.001, bottom - top); }
    [[nodiscard]] bool isDefault() const {
        return std::abs(left) < 1e-5 && std::abs(top) < 1e-5
            && std::abs(right - 1.0) < 1e-5 && std::abs(bottom - 1.0) < 1e-5;
    }

    void clamp() {
        left = std::clamp(left, 0.0, 0.99);
        top = std::clamp(top, 0.0, 0.99);
        right = std::clamp(right, left + 0.01, 1.0);
        bottom = std::clamp(bottom, top + 0.01, 1.0);
    }

    [[nodiscard]] bool operator==(const CropRect& o) const {
        return qFuzzyCompare(left + 1.0, o.left + 1.0)
            && qFuzzyCompare(top + 1.0, o.top + 1.0)
            && qFuzzyCompare(right + 1.0, o.right + 1.0)
            && qFuzzyCompare(bottom + 1.0, o.bottom + 1.0);
    }
};

enum class ItemType : uint8_t {
    Image = 0,
    Note = 1,
    Group = 2,
    Stroke = 3,
};

enum class CanvasBgMode : uint8_t {
    FollowTheme = 0,
    NeutralGray = 1,
    Transparent = 2,
    CustomColor = 3,
};

enum class GridMode : uint8_t {
    None = 0,
    Dots = 1,
    Lines = 2,
};

enum class CompositionGrid : uint8_t {
    None = 0,
    RuleOfThirds = 1,
    GoldenRatio = 2,
    CenterCross = 3,
    Grid4x4 = 4,
};

enum class ThemeSourcePref : uint8_t {
    Auto = 0,
    Qt6ct = 1,
    Kvantum = 2,
    GtkCss = 3,
    SystemPalette = 4,
};

enum class MarkupTool : uint8_t {
    None = 0,
    Pen = 1,
    Highlighter = 2,
    Arrow = 3,
    Rect = 4,
};

struct StrokePoint {
    QPointF pos;
    float pressure = 1.0f;
};

struct ThemePalette {
    QColor canvasBg{28, 28, 32};
    QColor canvasGridMinor{255, 255, 255, 16};
    QColor canvasGridMajor{255, 255, 255, 32};

    QColor surfaceBg{36, 36, 42};
    QColor surfaceAltBg{46, 46, 54};
    QColor surfaceBorder{72, 72, 84};

    QColor textPrimary{236, 236, 242};
    QColor textSecondary{178, 178, 190};
    QColor textMuted{128, 128, 142};

    QColor accent{122, 162, 247};
    QColor accentText{18, 18, 22};
    QColor accentSoft{122, 162, 247, 56};

    QColor selectionBorder{122, 162, 247};
    QColor selectionFill{122, 162, 247, 36};
    QColor handleFill{245, 245, 250};
    QColor handleBorder{122, 162, 247};

    QColor noteBg{44, 44, 52, 242};
    QColor noteBorder{82, 82, 96};
    QColor noteText{236, 236, 242};

    QColor groupBg{122, 162, 247, 18};
    QColor groupBorder{122, 162, 247, 110};

    QColor danger{247, 118, 142};
    QColor warning{224, 175, 104};
    QColor success{158, 206, 106};

    bool isDark = true;
    QString sourceName = QStringLiteral("system");
    QString detailName;
};

} // namespace pureclone
