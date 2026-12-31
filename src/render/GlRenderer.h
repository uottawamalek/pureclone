#pragma once

#include "Camera.h"
#include "TextureCache.h"
#include "core/Scene.h"
#include "core/Types.h"

#include <QMatrix4x4>
#include <QOpenGLBuffer>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLVertexArrayObject>
#include <QPointF>
#include <QRectF>

#include <memory>
#include <optional>
#include <vector>

namespace pureclone {

struct OverlayRenderState {
    bool showTransformHandles = true;
    bool cropMode = false;
    ItemId cropTargetId = kInvalidItemId;
    CompositionGrid compGrid = CompositionGrid::None;
    std::optional<QRectF> marqueeScreenRect;
    std::vector<StrokePoint> activeStrokeWorld;
    MarkupTool activeStrokeTool = MarkupTool::None;
    float activeStrokeWidth = 4.0f;
    QColor activeStrokeColor{247, 118, 142, 235};
};

class GlRenderer {
public:
    GlRenderer() = default;
    ~GlRenderer() = default;

    bool initialize(QOpenGLExtraFunctions* gl);
    void release(QOpenGLExtraFunctions* gl);

    void render(QOpenGLExtraFunctions* gl,
                const Scene& scene,
                const Camera& camera,
                TextureCache& texCache,
                const ThemePalette& theme,
                const QSizeF& viewportLogicalSize,
                float devicePixelRatio,
                const OverlayRenderState& overlay);

    [[nodiscard]] bool isInitialized() const { return initialized_; }

    // Effective canvas clear color based on CanvasBgMode + ThemePalette + opacity
    static QColor resolveCanvasColor(const Scene& scene, const ThemePalette& theme);

private:
    struct SolidVertex {
        float x, y;
        float r, g, b, a;
    };

    void drawBackgroundGrid(QOpenGLExtraFunctions* gl,
                            const Scene& scene,
                            const Camera& camera,
                            const ThemePalette& theme,
                            const QSizeF& vp);

    void drawTexturedQuad(QOpenGLExtraFunctions* gl,
                          const QMatrix4x4& proj,
                          const SceneItem& item,
                          const Camera& camera,
                          const QSizeF& vp,
                          GLuint texId,
                          bool nearestFilter,
                          const QVector4D& uvRect,
                          float opacity,
                          bool grayscale,
                          float cornerRadiusPx,
                          bool isPlaceholder,
                          const QColor& placeholderColor);

    void flushSolidTriangles(QOpenGLExtraFunctions* gl, const QMatrix4x4& proj);
    void pushSolidRect(const QRectF& screenRect, const QColor& color);
    void pushSolidQuad(const QPointF& p0, const QPointF& p1, const QPointF& p2, const QPointF& p3,
                       const QColor& color);
    void pushSolidLine(const QPointF& a, const QPointF& b, float thicknessPx, const QColor& color);
    void pushPolylineOutline(const std::array<QPointF, 4>& pts, float thicknessPx, const QColor& color);
    void pushCircle(const QPointF& center, float radiusPx, const QColor& color, int segments = 18);
    void pushStrokeItem(const SceneItem& item, const Camera& camera, const QSizeF& vp, const ThemePalette& theme);
    void pushLiveStroke(const std::vector<StrokePoint>& worldPts, MarkupTool tool,
                        float widthWorld, const QColor& color,
                        const Camera& camera, const QSizeF& vp);

    bool initialized_ = false;
    bool isGles_ = false;

    std::unique_ptr<QOpenGLShaderProgram> imageProg_;
    std::unique_ptr<QOpenGLShaderProgram> gridProg_;
    std::unique_ptr<QOpenGLShaderProgram> solidProg_;

    QOpenGLVertexArrayObject quadVao_;
    QOpenGLBuffer quadVbo_{QOpenGLBuffer::VertexBuffer};

    QOpenGLVertexArrayObject solidVao_;
    QOpenGLBuffer solidVbo_{QOpenGLBuffer::VertexBuffer};
    std::vector<SolidVertex> solidBatch_;
};

} // namespace pureclone
