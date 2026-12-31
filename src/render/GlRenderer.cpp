#include "GlRenderer.h"

#include <QOpenGLContext>
#include <QVector2D>
#include <QVector4D>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>

namespace pureclone {

namespace {

QByteArray shaderPrefix(bool isGles) {
    if (isGles) {
        return QByteArrayLiteral("#version 300 es\nprecision highp float;\n");
    }
    return QByteArrayLiteral("#version 330 core\n");
}

const char* kImageVertSrc = R"(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;

uniform mat4 uProj;
uniform mat4 uModel;
uniform vec4 uUvRect; // (u0, v0, u1, v1)

out vec2 vUv;
out vec2 vLocalUv;

void main() {
    gl_Position = uProj * uModel * vec4(aPos, 0.0, 1.0);
    vLocalUv = aUv;
    vUv = vec2(mix(uUvRect.x, uUvRect.z, aUv.x), mix(uUvRect.y, uUvRect.w, aUv.y));
}
)";

const char* kImageFragSrc = R"(
in vec2 vUv;
in vec2 vLocalUv;
out vec4 fragColor;

uniform sampler2D uTex;
uniform float uOpacity;
uniform float uGrayscale;
uniform float uCornerRadius;
uniform vec2 uRectSize;
uniform int uPlaceholder;
uniform vec4 uPlaceholderColor;

float roundedBoxSdf(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + r;
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

void main() {
    vec4 col;
    if (uPlaceholder != 0) {
        // Subtle diagonal shimmer placeholder while async decode completes
        float stripe = 0.5 + 0.5 * sin((vLocalUv.x + vLocalUv.y) * 18.0);
        col = vec4(uPlaceholderColor.rgb * (0.94 + 0.08 * stripe), uPlaceholderColor.a);
    } else {
        col = texture(uTex, vUv);
    }

    if (uGrayscale > 0.5) {
        float lum = dot(col.rgb, vec3(0.2126, 0.7152, 0.0722));
        col.rgb = vec3(lum);
    }

    float mask = 1.0;
    if (uCornerRadius > 0.5) {
        vec2 p = (vLocalUv - 0.5) * uRectSize;
        float d = roundedBoxSdf(p, uRectSize * 0.5, uCornerRadius);
        mask = 1.0 - smoothstep(-0.75, 0.75, d);
    }

    float a = col.a * uOpacity * mask;
    // Output premultiplied alpha for clean Wayland translucency
    fragColor = vec4(col.rgb * a, a);
}
)";

const char* kGridVertSrc = R"(
layout(location = 0) in vec2 aPos;
out vec2 vNdc;
void main() {
    vNdc = aPos * 2.0; // quad is [-0.5..0.5] -> [-1..1]
    gl_Position = vec4(vNdc, 0.0, 1.0);
}
)";

const char* kGridFragSrc = R"(
in vec2 vNdc;
out vec4 fragColor;

uniform vec2 uViewport;
uniform vec2 uCamCenter;
uniform float uZoom;
uniform float uFlipX;
uniform int uGridMode; // 1 = dots, 2 = lines
uniform vec4 uMinorColor;
uniform vec4 uMajorColor;

void main() {
    vec2 screen = vec2((vNdc.x * 0.5 + 0.5) * uViewport.x,
                       (0.5 - vNdc.y * 0.5) * uViewport.y);
    vec2 world = vec2(
        uCamCenter.x + (screen.x - uViewport.x * 0.5) / uZoom * uFlipX,
        uCamCenter.y + (screen.y - uViewport.y * 0.5) / uZoom
    );

    // Choose crisp power-of-2 world spacing so screen step stays in [24px .. 64px]
    float rawStep = 36.0 / max(uZoom, 0.001);
    float logStep = floor(log2(max(rawStep, 1.0)));
    float minorStep = pow(2.0, logStep);
    float majorStep = minorStep * 4.0;

    float minorAlpha = 0.0;
    float majorAlpha = 0.0;

    if (uGridMode == 1) {
        vec2 cell = mod(world + minorStep * 0.5, minorStep) - minorStep * 0.5;
        float distPx = length(cell) * uZoom;
        minorAlpha = 1.0 - smoothstep(1.0, 1.9, distPx);

        vec2 cellMaj = mod(world + majorStep * 0.5, majorStep) - majorStep * 0.5;
        float distMajPx = length(cellMaj) * uZoom;
        majorAlpha = 1.0 - smoothstep(1.5, 2.5, distMajPx);
    } else if (uGridMode == 2) {
        vec2 cell = abs(mod(world + minorStep * 0.5, minorStep) - minorStep * 0.5) * uZoom;
        float dMin = min(cell.x, cell.y);
        minorAlpha = 1.0 - smoothstep(0.4, 1.2, dMin);

        vec2 cellMaj = abs(mod(world + majorStep * 0.5, majorStep) - majorStep * 0.5) * uZoom;
        float dMaj = min(cellMaj.x, cellMaj.y);
        majorAlpha = 1.0 - smoothstep(0.5, 1.35, dMaj);
    }

    vec4 col = uMinorColor * minorAlpha;
    vec4 maj = uMajorColor * majorAlpha;
    vec4 outC = maj + col * (1.0 - maj.a);
    float a = outC.a;
    if (a < 0.002) discard;
    fragColor = vec4(outC.rgb * a, a);
}
)";

const char* kSolidVertSrc = R"(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec4 aColor;
uniform mat4 uProj;
out vec4 vColor;
void main() {
    gl_Position = uProj * vec4(aPos, 0.0, 1.0);
    vColor = aColor;
}
)";

const char* kSolidFragSrc = R"(
in vec4 vColor;
out vec4 fragColor;
void main() {
    fragColor = vec4(vColor.rgb * vColor.a, vColor.a);
}
)";

} // namespace

QColor GlRenderer::resolveCanvasColor(const Scene& scene, const ThemePalette& theme) {
    QColor bg;
    switch (scene.bgMode()) {
    case CanvasBgMode::FollowTheme:
        bg = theme.canvasBg;
        bg.setAlphaF(scene.bgOpacity());
        break;
    case CanvasBgMode::NeutralGray:
        bg = QColor(118, 118, 118); // Neutral ~18% perceptual mid-gray for art critique
        bg.setAlphaF(scene.bgOpacity());
        break;
    case CanvasBgMode::Transparent:
        bg = theme.canvasBg;
        bg.setAlphaF(std::min(scene.bgOpacity(), 0.01f));
        break;
    case CanvasBgMode::CustomColor:
        bg = scene.customBgColor();
        bg.setAlphaF(scene.bgOpacity());
        break;
    }
    return bg;
}

bool GlRenderer::initialize(QOpenGLExtraFunctions* gl) {
    if (!gl) return false;
    auto* ctx = QOpenGLContext::currentContext();
    isGles_ = ctx && ctx->isOpenGLES();
    const QByteArray pre = shaderPrefix(isGles_);

    auto compile = [&](const char* vs, const char* fs) -> std::unique_ptr<QOpenGLShaderProgram> {
        auto prog = std::make_unique<QOpenGLShaderProgram>();
        if (!prog->addShaderFromSourceCode(QOpenGLShader::Vertex, pre + vs)) return nullptr;
        if (!prog->addShaderFromSourceCode(QOpenGLShader::Fragment, pre + fs)) return nullptr;
        if (!prog->link()) return nullptr;
        return prog;
    };

    imageProg_ = compile(kImageVertSrc, kImageFragSrc);
    gridProg_ = compile(kGridVertSrc, kGridFragSrc);
    solidProg_ = compile(kSolidVertSrc, kSolidFragSrc);
    if (!imageProg_ || !gridProg_ || !solidProg_) {
        return false;
    }

    // Unit quad centered at (0,0) covering [-0.5..0.5] x [-0.5..0.5]
    static constexpr float kQuadVerts[] = {
        -0.5f, -0.5f,  0.0f, 0.0f,
         0.5f, -0.5f,  1.0f, 0.0f,
         0.5f,  0.5f,  1.0f, 1.0f,
        -0.5f, -0.5f,  0.0f, 0.0f,
         0.5f,  0.5f,  1.0f, 1.0f,
        -0.5f,  0.5f,  0.0f, 1.0f,
    };
    quadVao_.create();
    quadVao_.bind();
    quadVbo_.create();
    quadVbo_.bind();
    quadVbo_.setUsagePattern(QOpenGLBuffer::StaticDraw);
    quadVbo_.allocate(kQuadVerts, sizeof(kQuadVerts));
    gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    gl->glEnableVertexAttribArray(1);
    gl->glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              reinterpret_cast<const void*>(2 * sizeof(float)));
    quadVao_.release();
    quadVbo_.release();

    // Dynamic solid geometry batch VAO/VBO
    solidVao_.create();
    solidVao_.bind();
    solidVbo_.create();
    solidVbo_.bind();
    solidVbo_.setUsagePattern(QOpenGLBuffer::StreamDraw);
    gl->glEnableVertexAttribArray(0);
    gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(SolidVertex), nullptr);
    gl->glEnableVertexAttribArray(1);
    gl->glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(SolidVertex),
                              reinterpret_cast<const void*>(2 * sizeof(float)));
    solidVao_.release();
    solidVbo_.release();

    initialized_ = true;
    return true;
}

void GlRenderer::release(QOpenGLExtraFunctions* /*gl*/) {
    imageProg_.reset();
    gridProg_.reset();
    solidProg_.reset();
    if (quadVao_.isCreated()) quadVao_.destroy();
    if (quadVbo_.isCreated()) quadVbo_.destroy();
    if (solidVao_.isCreated()) solidVao_.destroy();
    if (solidVbo_.isCreated()) solidVbo_.destroy();
    initialized_ = false;
}

void GlRenderer::drawBackgroundGrid(QOpenGLExtraFunctions* gl,
                                    const Scene& scene,
                                    const Camera& camera,
                                    const ThemePalette& theme,
                                    const QSizeF& vp) {
    if (scene.gridMode() == GridMode::None || scene.bgMode() == CanvasBgMode::Transparent) {
        return;
    }

    gridProg_->bind();
    gridProg_->setUniformValue("uViewport", QVector2D(float(vp.width()), float(vp.height())));
    gridProg_->setUniformValue("uCamCenter", QVector2D(float(camera.center().x()), float(camera.center().y())));
    gridProg_->setUniformValue("uZoom", float(camera.zoom()));
    gridProg_->setUniformValue("uFlipX", camera.flipBoardH() ? -1.0f : 1.0f);
    gridProg_->setUniformValue("uGridMode", static_cast<int>(scene.gridMode()));

    auto toVec4 = [](const QColor& c) {
        return QVector4D(c.redF(), c.greenF(), c.blueF(), c.alphaF());
    };
    gridProg_->setUniformValue("uMinorColor", toVec4(theme.canvasGridMinor));
    gridProg_->setUniformValue("uMajorColor", toVec4(theme.canvasGridMajor));

    quadVao_.bind();
    gl->glDrawArrays(GL_TRIANGLES, 0, 6);
    quadVao_.release();
    gridProg_->release();
}

void GlRenderer::drawTexturedQuad(QOpenGLExtraFunctions* gl,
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
                                  const QColor& placeholderColor) {
    const QSizeF lsz = item.localSize();
    const QPointF screenCenter = camera.worldToScreen(item.transform.pos, vp);
    const float wPx = float(lsz.width() * item.transform.scaleX * camera.zoom());
    const float hPx = float(lsz.height() * item.transform.scaleY * camera.zoom());

    QMatrix4x4 model;
    model.translate(float(screenCenter.x()), float(screenCenter.y()), 0.0f);
    const float rotSign = camera.flipBoardH() ? -1.0f : 1.0f;
    model.rotate(float(item.transform.rotationDeg) * rotSign, 0.0f, 0.0f, 1.0f);
    model.scale(camera.flipBoardH() ? -wPx : wPx, hPx, 1.0f);

    imageProg_->bind();
    imageProg_->setUniformValue("uProj", proj);
    imageProg_->setUniformValue("uModel", model);
    imageProg_->setUniformValue("uUvRect", uvRect);
    imageProg_->setUniformValue("uOpacity", opacity);
    imageProg_->setUniformValue("uGrayscale", grayscale ? 1.0f : 0.0f);
    imageProg_->setUniformValue("uCornerRadius", cornerRadiusPx);
    imageProg_->setUniformValue("uRectSize", QVector2D(std::abs(wPx), std::abs(hPx)));
    imageProg_->setUniformValue("uPlaceholder", isPlaceholder ? 1 : 0);
    imageProg_->setUniformValue("uPlaceholderColor",
                                QVector4D(placeholderColor.redF(), placeholderColor.greenF(),
                                          placeholderColor.blueF(), placeholderColor.alphaF()));

    if (!isPlaceholder && texId != 0) {
        gl->glActiveTexture(GL_TEXTURE0);
        gl->glBindTexture(GL_TEXTURE_2D, texId);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nearestFilter ? GL_NEAREST : GL_LINEAR);
        imageProg_->setUniformValue("uTex", 0);
    }

    quadVao_.bind();
    gl->glDrawArrays(GL_TRIANGLES, 0, 6);
    quadVao_.release();

    if (!isPlaceholder && texId != 0) {
        gl->glBindTexture(GL_TEXTURE_2D, 0);
    }
    imageProg_->release();
}

void GlRenderer::pushSolidQuad(const QPointF& p0, const QPointF& p1, const QPointF& p2, const QPointF& p3,
                               const QColor& color) {
    const float r = color.redF(), g = color.greenF(), b = color.blueF(), a = color.alphaF();
    const SolidVertex v0{float(p0.x()), float(p0.y()), r, g, b, a};
    const SolidVertex v1{float(p1.x()), float(p1.y()), r, g, b, a};
    const SolidVertex v2{float(p2.x()), float(p2.y()), r, g, b, a};
    const SolidVertex v3{float(p3.x()), float(p3.y()), r, g, b, a};
    solidBatch_.push_back(v0);
    solidBatch_.push_back(v1);
    solidBatch_.push_back(v2);
    solidBatch_.push_back(v0);
    solidBatch_.push_back(v2);
    solidBatch_.push_back(v3);
}

void GlRenderer::pushSolidRect(const QRectF& r, const QColor& color) {
    pushSolidQuad(r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft(), color);
}

void GlRenderer::pushSolidLine(const QPointF& a, const QPointF& b, float thicknessPx, const QColor& color) {
    const QPointF d = b - a;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-4) return;
    const double half = thicknessPx * 0.5;
    const QPointF n(-d.y() / len * half, d.x() / len * half);
    pushSolidQuad(a + n, b + n, b - n, a - n, color);
}

void GlRenderer::pushPolylineOutline(const std::array<QPointF, 4>& pts, float thicknessPx, const QColor& color) {
    for (int i = 0; i < 4; ++i) {
        pushSolidLine(pts[i], pts[(i + 1) % 4], thicknessPx, color);
        pushCircle(pts[i], thicknessPx * 0.5f, color, 8);
    }
}

void GlRenderer::pushCircle(const QPointF& center, float radiusPx, const QColor& color, int segments) {
    const float r = color.redF(), g = color.greenF(), b = color.blueF(), a = color.alphaF();
    const SolidVertex c{float(center.x()), float(center.y()), r, g, b, a};
    for (int i = 0; i < segments; ++i) {
        const double a0 = (2.0 * M_PI * i) / segments;
        const double a1 = (2.0 * M_PI * (i + 1)) / segments;
        const SolidVertex v0{float(center.x() + std::cos(a0) * radiusPx),
                             float(center.y() + std::sin(a0) * radiusPx), r, g, b, a};
        const SolidVertex v1{float(center.x() + std::cos(a1) * radiusPx),
                             float(center.y() + std::sin(a1) * radiusPx), r, g, b, a};
        solidBatch_.push_back(c);
        solidBatch_.push_back(v0);
        solidBatch_.push_back(v1);
    }
}

void GlRenderer::pushLiveStroke(const std::vector<StrokePoint>& worldPts,
                                MarkupTool tool,
                                float widthWorld,
                                const QColor& color,
                                const Camera& camera,
                                const QSizeF& vp) {
    if (worldPts.size() < 2) return;
    const float pxW = std::clamp(float(widthWorld * camera.zoom()), 1.5f, 80.0f);

    if (tool == MarkupTool::Rect) {
        const QPointF a = camera.worldToScreen(worldPts.front().pos, vp);
        const QPointF b = camera.worldToScreen(worldPts.back().pos, vp);
        const std::array<QPointF, 4> corners{
            QPointF(a.x(), a.y()), QPointF(b.x(), a.y()),
            QPointF(b.x(), b.y()), QPointF(a.x(), b.y())
        };
        pushPolylineOutline(corners, pxW, color);
        return;
    }

    if (tool == MarkupTool::Arrow) {
        const QPointF a = camera.worldToScreen(worldPts.front().pos, vp);
        const QPointF b = camera.worldToScreen(worldPts.back().pos, vp);
        pushSolidLine(a, b, pxW, color);
        const QPointF d = b - a;
        const double len = std::hypot(d.x(), d.y());
        if (len > 4.0) {
            const QPointF dir = d / len;
            const QPointF perp(-dir.y(), dir.x());
            const double headLen = std::clamp(double(pxW) * 4.2, 12.0, std::min(48.0, len * 0.45));
            const QPointF left = b - dir * headLen + perp * (headLen * 0.55);
            const QPointF right = b - dir * headLen - perp * (headLen * 0.55);
            pushSolidLine(b, left, pxW, color);
            pushSolidLine(b, right, pxW, color);
            pushCircle(b, pxW * 0.5f, color, 8);
        }
        return;
    }

    // Pen & Highlighter polyline with smooth round joins
    for (size_t i = 1; i < worldPts.size(); ++i) {
        const QPointF p0 = camera.worldToScreen(worldPts[i - 1].pos, vp);
        const QPointF p1 = camera.worldToScreen(worldPts[i].pos, vp);
        const float w = pxW * std::clamp(worldPts[i].pressure, 0.35f, 1.5f);
        pushSolidLine(p0, p1, w, color);
        pushCircle(p1, w * 0.5f, color, 8);
    }
}

void GlRenderer::pushStrokeItem(const SceneItem& item, const Camera& camera,
                                const QSizeF& vp, const ThemePalette& theme) {
    if (item.strokePoints.size() < 2) return;
    std::vector<StrokePoint> worldPts;
    worldPts.reserve(item.strokePoints.size());
    for (const auto& sp : item.strokePoints) {
        worldPts.push_back(StrokePoint{item.transform.toWorld(sp.pos), sp.pressure});
    }
    QColor col = item.strokeUseAccent ? theme.accent : item.strokeColor;
    col.setAlphaF(col.alphaF() * item.opacity);
    const float avgScale = float(0.5 * (item.transform.scaleX + item.transform.scaleY));
    pushLiveStroke(worldPts, item.strokeKind, item.strokeWidth * avgScale, col, camera, vp);
}

void GlRenderer::flushSolidTriangles(QOpenGLExtraFunctions* gl, const QMatrix4x4& proj) {
    if (solidBatch_.empty()) return;

    solidProg_->bind();
    solidProg_->setUniformValue("uProj", proj);

    solidVao_.bind();
    solidVbo_.bind();
    solidVbo_.allocate(solidBatch_.data(), static_cast<int>(solidBatch_.size() * sizeof(SolidVertex)));
    gl->glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(solidBatch_.size()));
    solidVbo_.release();
    solidVao_.release();
    solidProg_->release();

    solidBatch_.clear();
}

void GlRenderer::render(QOpenGLExtraFunctions* gl,
                        const Scene& scene,
                        const Camera& camera,
                        TextureCache& texCache,
                        const ThemePalette& theme,
                        const QSizeF& vp,
                        float dpr,
                        const OverlayRenderState& overlay) {
    if (!initialized_ || !gl || vp.width() <= 0.0 || vp.height() <= 0.0) return;

    texCache.beginFrame();
    texCache.processPendingUploads(gl, 4.0);

    gl->glViewport(0, 0, int(std::round(vp.width() * dpr)), int(std::round(vp.height() * dpr)));
    gl->glDisable(GL_DEPTH_TEST);
    gl->glEnable(GL_BLEND);
    gl->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // Premultiplied alpha

    // Clear with premultiplied canvas color (supports Wayland translucent overlay!)
    const QColor clearCol = resolveCanvasColor(scene, theme);
    const float a = clearCol.alphaF();
    gl->glClearColor(clearCol.redF() * a, clearCol.greenF() * a, clearCol.blueF() * a, a);
    gl->glClear(GL_COLOR_BUFFER_BIT);

    // Infinite procedural dot/line grid
    drawBackgroundGrid(gl, scene, camera, theme, vp);

    QMatrix4x4 proj;
    proj.ortho(0.0f, float(vp.width()), float(vp.height()), 0.0f, -1.0f, 1.0f);

    const QRectF visWorld = camera.visibleWorldRect(vp);
    const auto ordered = scene.sortedForRender();

    // Pass 1: Group frames behind items
    solidBatch_.clear();
    for (const SceneItem* item : ordered) {
        if (item->type != ItemType::Group) continue;
        if (!visWorld.intersects(item->worldBounds())) continue;

        const auto wc = item->worldCorners();
        std::array<QPointF, 4> sc;
        for (int i = 0; i < 4; ++i) sc[i] = camera.worldToScreen(wc[i], vp);

        QColor fill = item->groupUseThemeColor ? theme.groupBg : item->groupCustomColor;
        QColor border = item->groupUseThemeColor ? theme.groupBorder : item->groupCustomColor;
        if (!item->groupUseThemeColor) {
            fill.setAlpha(28);
            border.setAlpha(155);
        }
        pushSolidQuad(sc[0], sc[1], sc[2], sc[3], fill);
        pushPolylineOutline(sc, item->selected ? 2.2f : 1.25f, item->selected ? theme.selectionBorder : border);
    }
    flushSolidTriangles(gl, proj);

    // Pass 2: Images and Notes (frustum culled!)
    for (const SceneItem* item : ordered) {
        if (item->type != ItemType::Image && item->type != ItemType::Note) continue;
        const QRectF wb = item->worldBounds();
        const bool visible = visWorld.intersects(wb);

        if (item->type == ItemType::Image) {
            const float screenSpan = float(std::max(wb.width(), wb.height()) * camera.zoom() * dpr);
            const TextureBinding tb = texCache.acquireImage(*item, screenSpan, visible);
            if (!visible) continue;

            float u0 = float(item->crop.left);
            float v0 = float(item->crop.top);
            float u1 = float(item->crop.right);
            float v1 = float(item->crop.bottom);
            if (item->flipH) std::swap(u0, u1);
            if (item->flipV) std::swap(v0, v1);

            const bool gray = item->grayscale || camera.globalGrayscale();
            const bool isPlaceholder = (tb.textureId == 0);
            QColor phCol = theme.surfaceAltBg;
            phCol.setAlpha(220);

            drawTexturedQuad(gl, proj, *item, camera, vp,
                             tb.textureId, item->nearestFilter,
                             QVector4D(u0, v0, u1, v1),
                             item->opacity, gray,
                             isPlaceholder ? 6.0f : 0.0f,
                             isPlaceholder, phCol);
        } else if (item->type == ItemType::Note) {
            if (!visible) continue;
            const TextureBinding tb = texCache.acquireNote(gl, *item, theme);
            drawTexturedQuad(gl, proj, *item, camera, vp,
                             tb.textureId, false,
                             QVector4D(0.0f, 0.0f, 1.0f, 1.0f),
                             item->opacity, camera.globalGrayscale(),
                             0.0f, tb.textureId == 0, theme.noteBg);
        }
    }

    // Pass 3: Freehand markup strokes
    for (const SceneItem* item : ordered) {
        if (item->type != ItemType::Stroke) continue;
        if (!visWorld.intersects(item->worldBounds())) continue;
        pushStrokeItem(*item, camera, vp, theme);
    }
    if (!overlay.activeStrokeWorld.empty() && overlay.activeStrokeTool != MarkupTool::None) {
        pushLiveStroke(overlay.activeStrokeWorld, overlay.activeStrokeTool,
                       overlay.activeStrokeWidth, overlay.activeStrokeColor, camera, vp);
    }

    // Pass 4: Selection outlines, Composition Grids, Crop Mask, Transform Handles, Marquee
    const auto selected = scene.selectedItems();
    for (const SceneItem* item : selected) {
        if (item->type == ItemType::Group) continue;
        const auto wc = item->worldCorners();
        std::array<QPointF, 4> sc;
        for (int i = 0; i < 4; ++i) sc[i] = camera.worldToScreen(wc[i], vp);

        // Composition grid overlay on selected images
        if (item->type == ItemType::Image && overlay.compGrid != CompositionGrid::None) {
            QColor gridCol = theme.accent;
            gridCol.setAlpha(175);
            auto lerpEdge = [&](double t) {
                const QPointF top = sc[0] + (sc[1] - sc[0]) * t;
                const QPointF bot = sc[3] + (sc[2] - sc[3]) * t;
                const QPointF left = sc[0] + (sc[3] - sc[0]) * t;
                const QPointF right = sc[1] + (sc[2] - sc[1]) * t;
                pushSolidLine(top, bot, 1.15f, gridCol);
                pushSolidLine(left, right, 1.15f, gridCol);
            };
            switch (overlay.compGrid) {
            case CompositionGrid::RuleOfThirds:
                lerpEdge(1.0 / 3.0);
                lerpEdge(2.0 / 3.0);
                break;
            case CompositionGrid::GoldenRatio:
                lerpEdge(0.381966);
                lerpEdge(0.618034);
                break;
            case CompositionGrid::CenterCross:
                lerpEdge(0.5);
                break;
            case CompositionGrid::Grid4x4:
                lerpEdge(0.25);
                lerpEdge(0.50);
                lerpEdge(0.75);
                break;
            case CompositionGrid::None:
                break;
            }
        }

        const QColor borderCol = item->locked ? theme.warning : theme.selectionBorder;
        const float borderW = (overlay.cropMode && item->id == overlay.cropTargetId) ? 2.5f : 1.75f;
        pushPolylineOutline(sc, borderW, borderCol);

        // Sleek on-canvas transform handles (when single selection or crop mode)
        if (overlay.showTransformHandles && selected.size() == 1 && !item->locked) {
            const bool isCropping = (overlay.cropMode && item->id == overlay.cropTargetId);
            const QColor hBorder = isCropping ? theme.warning : theme.handleBorder;

            // 4 corner handles
            for (int i = 0; i < 4; ++i) {
                pushCircle(sc[i], 6.0f, hBorder, 16);
                pushCircle(sc[i], 4.2f, theme.handleFill, 16);
            }

            if (isCropping) {
                // Edge midpoint crop handles
                for (int i = 0; i < 4; ++i) {
                    const QPointF mid = (sc[i] + sc[(i + 1) % 4]) * 0.5;
                    pushCircle(mid, 5.5f, hBorder, 16);
                    pushCircle(mid, 3.6f, theme.handleFill, 16);
                }
            } else {
                // Top rotation stem & handle nub
                const QPointF topMid = (sc[0] + sc[1]) * 0.5;
                QPointF upDir = (sc[0] - sc[3]);
                const double len = std::hypot(upDir.x(), upDir.y());
                if (len > 1.0) {
                    upDir /= len;
                    const QPointF rotNub = topMid + upDir * 24.0;
                    pushSolidLine(topMid, rotNub, 1.5f, hBorder);
                    pushCircle(rotNub, 6.0f, hBorder, 16);
                    pushCircle(rotNub, 4.0f, theme.handleFill, 16);
                }
            }
        }
    }

    // Multi-selection group bounding box
    if (selected.size() > 1) {
        const QRectF sb = scene.selectionBounds();
        const QPointF p0 = camera.worldToScreen(sb.topLeft(), vp);
        const QPointF p1 = camera.worldToScreen(sb.topRight(), vp);
        const QPointF p2 = camera.worldToScreen(sb.bottomRight(), vp);
        const QPointF p3 = camera.worldToScreen(sb.bottomLeft(), vp);
        QColor soft = theme.selectionBorder;
        soft.setAlpha(120);
        pushPolylineOutline({p0, p1, p2, p3}, 1.25f, soft);
    }

    // Marquee box
    if (overlay.marqueeScreenRect.has_value()) {
        const QRectF mr = overlay.marqueeScreenRect->normalized();
        pushSolidRect(mr, theme.selectionFill);
        pushPolylineOutline({mr.topLeft(), mr.topRight(), mr.bottomRight(), mr.bottomLeft()},
                            1.5f, theme.selectionBorder);
    }

    flushSolidTriangles(gl, proj);

    // Adaptive LRU VRAM maintenance
    texCache.evictIfOverBudget(gl);
}

} // namespace pureclone
