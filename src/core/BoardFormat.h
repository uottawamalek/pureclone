#pragma once

#include "MediaStore.h"
#include "Scene.h"

#include <QPointF>
#include <QString>

namespace pureclone {

struct CameraState {
    QPointF center{0.0, 0.0};
    double zoom = 1.0;
    bool flipBoardH = false;
    bool globalGrayscale = false;
};

struct BoardLoadResult {
    bool ok = false;
    QString error;
    CameraState camera;
    int loadedItems = 0;
    int missingLinkedFiles = 0;
};

class BoardFormat {
public:
    static constexpr const char* kMagic = "PClone01";
    static constexpr uint32_t kVersion = 1;

    static bool save(const QString& filePath,
                     const Scene& scene,
                     MediaStore& media,
                     const CameraState& camera,
                     QString* errorOut = nullptr);

    static BoardLoadResult load(const QString& filePath,
                                Scene& scene,
                                MediaStore& media);

    static bool isPcloneFile(const QString& filePath);
};

} // namespace pureclone
