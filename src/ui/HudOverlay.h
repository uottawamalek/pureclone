#pragma once

#include "core/Scene.h"
#include "core/Types.h"
#include "render/Camera.h"

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QString>
#include <QTimer>
#include <QWidget>

namespace pureclone {

struct HudState {
    double zoom = 1.0;
    size_t totalItems = 0;
    size_t selectedCount = 0;
    bool boardEmpty = true;
    bool flipBoardH = false;
    bool globalGrayscale = false;
    bool cropMode = false;
    bool clickThrough = false;
    bool canvasLocked = false;
    CanvasBgMode bgMode = CanvasBgMode::FollowTheme;
    float bgOpacity = 1.0f;
    CompositionGrid compGrid = CompositionGrid::None;
    MarkupTool markupTool = MarkupTool::None;
    QString boardName;
    bool dirty = false;
    bool showPills = true;

    // Eyedropper loupe
    bool eyedropperActive = false;
    QPointF cursorPos;
    QColor sampledColor;
    QImage loupePatch; // 11x11 pixels around cursor
};

class HudOverlay : public QWidget {
    Q_OBJECT
public:
    explicit HudOverlay(QWidget* parent = nullptr);

    void setTheme(const ThemePalette& theme);
    void setHudState(const HudState& state);
    void setSceneAndCamera(const Scene* scene, const Camera* camera);
    void showToast(const QString& message, int durationMs = 2200);
    void pokeActivity(); // Briefly reveals zoom/status HUD pill

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    ThemePalette theme_;
    HudState state_;
    const Scene* scene_ = nullptr;
    const Camera* camera_ = nullptr;

    QString toastMessage_;
    QTimer toastTimer_;
    QTimer hudFadeTimer_;
    bool hudVisible_ = false;
};

} // namespace pureclone
