#pragma once

#include "MediaStore.h"
#include "Scene.h"

#include <QString>

namespace pureclone {

struct PurImportResult {
    bool ok = false;
    int importedImages = 0;
    int importedNotes = 0;
    bool preservedLayout = false;
    QString warning;
    QString error;
};

class PurImporter {
public:
    // Imports PureRef 1.x / 2.x .pur files into scene & media store.
    // Combines structured metadata extraction with resilient embedded image & zlib stream recovery.
    static PurImportResult importFile(const QString& filePath, Scene& scene, MediaStore& media);
    static PurImportResult importBytes(const QByteArray& rawBytes,
                                       const QString& sourceName,
                                       Scene& scene,
                                       MediaStore& media);
};

} // namespace pureclone
