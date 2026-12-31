#include "BoardFormat.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <zlib.h>
#include <cstring>
#include <unordered_set>

namespace pureclone {

namespace {

#pragma pack(push, 1)
struct FileHeader {
    char magic[8];
    uint32_t version;
    uint32_t flags;        // bit 0: metadata zlib compressed
    uint64_t metaOffset;
    uint64_t metaStoredSize;
    uint64_t metaRawSize;
    uint64_t indexOffset;
    uint64_t blobCount;
    uint64_t reserved;
};

struct BlobIndexEntry {
    char hashHex[64];
    uint64_t offset;
    uint64_t storedSize;
    uint64_t rawSize;
    uint32_t codec;        // 0 = raw, 1 = zlib
    uint32_t width;
    uint32_t height;
    uint32_t flags;        // bit 0: animated, bit 1: vector
    char format[8];
};
#pragma pack(pop)

static_assert(sizeof(FileHeader) == 64);
static_assert(sizeof(BlobIndexEntry) == 112);

QByteArray zlibCompressFast(const QByteArray& raw) {
    uLongf bound = compressBound(static_cast<uLong>(raw.size()));
    QByteArray out(static_cast<qsizetype>(bound), Qt::Uninitialized);
    const int rc = compress2(reinterpret_cast<Bytef*>(out.data()), &bound,
                             reinterpret_cast<const Bytef*>(raw.constData()),
                             static_cast<uLong>(raw.size()), 3);
    if (rc != Z_OK) return {};
    out.resize(static_cast<qsizetype>(bound));
    return out;
}

QByteArray zlibDecompressExact(const uchar* src, uint64_t storedSize, uint64_t rawSize) {
    if (!src || storedSize == 0 || rawSize == 0 || rawSize > (256ULL << 20)) return {};
    QByteArray out(static_cast<qsizetype>(rawSize), Qt::Uninitialized);
    uLongf dest = static_cast<uLongf>(rawSize);
    const int rc = uncompress(reinterpret_cast<Bytef*>(out.data()), &dest,
                              reinterpret_cast<const Bytef*>(src), static_cast<uLong>(storedSize));
    if (rc != Z_OK) return {};
    out.resize(static_cast<qsizetype>(dest));
    return out;
}

bool shouldCompressBlob(const QByteArray& format) {
    const QByteArray fmt = format.toLower();
    // Already heavily compressed image formats gain nothing from zlib
    if (fmt == "png" || fmt == "jpg" || fmt == "jpeg" || fmt == "webp" || fmt == "gif" || fmt == "avif") {
        return false;
    }
    return true;
}

QJsonObject serializeItem(const SceneItem& it) {
    QJsonObject o;
    o["id"] = static_cast<qint64>(it.id);
    o["type"] = static_cast<int>(it.type);
    o["parentId"] = static_cast<qint64>(it.parentId);
    o["x"] = it.transform.pos.x();
    o["y"] = it.transform.pos.y();
    o["sx"] = it.transform.scaleX;
    o["sy"] = it.transform.scaleY;
    o["rot"] = it.transform.rotationDeg;
    o["z"] = static_cast<qint64>(it.zIndex);
    o["opacity"] = static_cast<double>(it.opacity);
    o["locked"] = it.locked;
    o["visible"] = it.visible;
    o["name"] = it.name;
    o["comment"] = it.comment;
    o["addedOrder"] = static_cast<qint64>(it.addedOrder);

    switch (it.type) {
    case ItemType::Image:
        o["mediaHash"] = it.mediaHash;
        o["sourcePath"] = it.sourcePath;
        o["linked"] = it.linked;
        o["pw"] = it.pixelSize.width();
        o["ph"] = it.pixelSize.height();
        o["cropL"] = it.crop.left;
        o["cropT"] = it.crop.top;
        o["cropR"] = it.crop.right;
        o["cropB"] = it.crop.bottom;
        o["flipH"] = it.flipH;
        o["flipV"] = it.flipV;
        o["grayscale"] = it.grayscale;
        o["nearest"] = it.nearestFilter;
        o["animated"] = it.isAnimated;
        o["animPlaying"] = it.animPlaying;
        o["animSpeed"] = static_cast<double>(it.animSpeed);
        o["vector"] = it.isVector;
        break;
    case ItemType::Note:
        o["text"] = it.text;
        o["nw"] = it.noteSize.width();
        o["nh"] = it.noteSize.height();
        o["fontSize"] = it.fontSize;
        o["useTheme"] = it.useThemeColors;
        if (it.customBgColor.isValid()) o["bgColor"] = it.customBgColor.name(QColor::HexArgb);
        if (it.customTextColor.isValid()) o["textColor"] = it.customTextColor.name(QColor::HexArgb);
        break;
    case ItemType::Group:
        o["gw"] = it.groupSize.width();
        o["gh"] = it.groupSize.height();
        o["collapsed"] = it.collapsed;
        o["groupUseTheme"] = it.groupUseThemeColor;
        if (it.groupCustomColor.isValid()) o["groupColor"] = it.groupCustomColor.name(QColor::HexArgb);
        break;
    case ItemType::Stroke: {
        o["strokeKind"] = static_cast<int>(it.strokeKind);
        o["strokeWidth"] = static_cast<double>(it.strokeWidth);
        o["strokeColor"] = it.strokeColor.name(QColor::HexArgb);
        o["strokeAccent"] = it.strokeUseAccent;
        QJsonArray pts;
        for (const auto& sp : it.strokePoints) {
            pts.append(sp.pos.x());
            pts.append(sp.pos.y());
            pts.append(static_cast<double>(sp.pressure));
        }
        o["pts"] = pts;
        break;
    }
    }
    return o;
}

SceneItem deserializeItem(const QJsonObject& o) {
    SceneItem it;
    it.id = static_cast<ItemId>(o.value("id").toInteger(0));
    it.type = static_cast<ItemType>(o.value("type").toInt(0));
    it.parentId = static_cast<ItemId>(o.value("parentId").toInteger(0));
    it.transform.pos = {o.value("x").toDouble(0.0), o.value("y").toDouble(0.0)};
    it.transform.scaleX = std::max(0.001, o.value("sx").toDouble(1.0));
    it.transform.scaleY = std::max(0.001, o.value("sy").toDouble(1.0));
    it.transform.rotationDeg = o.value("rot").toDouble(0.0);
    it.zIndex = static_cast<int64_t>(o.value("z").toInteger(0));
    it.opacity = static_cast<float>(std::clamp(o.value("opacity").toDouble(1.0), 0.02, 1.0));
    it.locked = o.value("locked").toBool(false);
    it.visible = o.value("visible").toBool(true);
    it.name = o.value("name").toString();
    it.comment = o.value("comment").toString();
    it.addedOrder = static_cast<uint64_t>(o.value("addedOrder").toInteger(0));

    switch (it.type) {
    case ItemType::Image:
        it.mediaHash = o.value("mediaHash").toString();
        it.sourcePath = o.value("sourcePath").toString();
        it.linked = o.value("linked").toBool(false);
        it.pixelSize = QSize(std::max(1, o.value("pw").toInt(256)),
                             std::max(1, o.value("ph").toInt(256)));
        it.crop.left = o.value("cropL").toDouble(0.0);
        it.crop.top = o.value("cropT").toDouble(0.0);
        it.crop.right = o.value("cropR").toDouble(1.0);
        it.crop.bottom = o.value("cropB").toDouble(1.0);
        it.crop.clamp();
        it.flipH = o.value("flipH").toBool(false);
        it.flipV = o.value("flipV").toBool(false);
        it.grayscale = o.value("grayscale").toBool(false);
        it.nearestFilter = o.value("nearest").toBool(false);
        it.isAnimated = o.value("animated").toBool(false);
        it.animPlaying = o.value("animPlaying").toBool(true);
        it.animSpeed = static_cast<float>(std::clamp(o.value("animSpeed").toDouble(1.0), 0.1, 4.0));
        it.isVector = o.value("vector").toBool(false);
        break;
    case ItemType::Note:
        it.text = o.value("text").toString();
        it.noteSize = QSizeF(o.value("nw").toDouble(260.0), o.value("nh").toDouble(120.0));
        it.fontSize = std::clamp(o.value("fontSize").toDouble(15.0), 8.0, 96.0);
        it.useThemeColors = o.value("useTheme").toBool(true);
        if (o.contains("bgColor")) it.customBgColor = QColor(o.value("bgColor").toString());
        if (o.contains("textColor")) it.customTextColor = QColor(o.value("textColor").toString());
        break;
    case ItemType::Group:
        it.groupSize = QSizeF(o.value("gw").toDouble(400.0), o.value("gh").toDouble(300.0));
        it.collapsed = o.value("collapsed").toBool(false);
        it.groupUseThemeColor = o.value("groupUseTheme").toBool(true);
        if (o.contains("groupColor")) it.groupCustomColor = QColor(o.value("groupColor").toString());
        break;
    case ItemType::Stroke: {
        it.strokeKind = static_cast<MarkupTool>(o.value("strokeKind").toInt(1));
        it.strokeWidth = static_cast<float>(std::clamp(o.value("strokeWidth").toDouble(4.0), 1.0, 64.0));
        it.strokeColor = QColor(o.value("strokeColor").toString("#ebf7768e"));
        it.strokeUseAccent = o.value("strokeAccent").toBool(false);
        const QJsonArray pts = o.value("pts").toArray();
        it.strokePoints.reserve(static_cast<size_t>(pts.size() / 3));
        for (qsizetype i = 0; i + 2 < pts.size(); i += 3) {
            it.strokePoints.push_back(StrokePoint{
                QPointF(pts[i].toDouble(), pts[i + 1].toDouble()),
                static_cast<float>(pts[i + 2].toDouble(1.0)),
            });
        }
        break;
    }
    }
    return it;
}

} // namespace

bool BoardFormat::isPcloneFile(const QString& filePath) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray magic = f.read(8);
    return magic == QByteArray(kMagic, 8);
}

bool BoardFormat::save(const QString& filePath,
                       const Scene& scene,
                       MediaStore& media,
                       const CameraState& camera,
                       QString* errorOut) {
    QFileInfo targetFi(filePath);
    QDir().mkpath(targetFi.absolutePath());

    // Build JSON metadata
    QJsonObject root;
    root["formatVersion"] = static_cast<int>(kVersion);

    QJsonObject camObj;
    camObj["cx"] = camera.center.x();
    camObj["cy"] = camera.center.y();
    camObj["zoom"] = camera.zoom;
    camObj["flipBoardH"] = camera.flipBoardH;
    camObj["globalGrayscale"] = camera.globalGrayscale;
    root["camera"] = camObj;

    QJsonObject sceneObj;
    sceneObj["bgMode"] = static_cast<int>(scene.bgMode());
    sceneObj["customBgColor"] = scene.customBgColor().name(QColor::HexArgb);
    sceneObj["bgOpacity"] = static_cast<double>(scene.bgOpacity());
    sceneObj["gridMode"] = static_cast<int>(scene.gridMode());
    sceneObj["canvasLocked"] = scene.canvasLocked();
    root["scene"] = sceneObj;

    QJsonArray itemsArr;
    std::vector<QString> embeddedHashes;
    std::unordered_set<QString> seenHashes;
    for (const auto& item : scene.items()) {
        itemsArr.append(serializeItem(item));
        if (item.type == ItemType::Image && !item.linked && !item.mediaHash.isEmpty()) {
            if (seenHashes.insert(item.mediaHash).second) {
                embeddedHashes.push_back(item.mediaHash);
            }
        }
    }
    root["items"] = itemsArr;

    const QByteArray rawMeta = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QByteArray storedMeta = rawMeta;
    uint32_t headerFlags = 0;
    if (rawMeta.size() > 4096) {
        QByteArray comp = zlibCompressFast(rawMeta);
        if (!comp.isEmpty() && comp.size() < rawMeta.size()) {
            storedMeta = std::move(comp);
            headerFlags |= 1u;
        }
    }

    // Write atomically to sibling temporary file
    const QString tmpPath = filePath + QStringLiteral(".tmp.%1").arg(QCoreApplication::applicationPid());
    QFile out(tmpPath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorOut) *errorOut = QStringLiteral("Cannot open file for writing: %1").arg(out.errorString());
        return false;
    }

    FileHeader hdr{};
    std::memcpy(hdr.magic, kMagic, 8);
    hdr.version = kVersion;
    hdr.flags = headerFlags;
    hdr.metaOffset = sizeof(FileHeader);
    hdr.metaStoredSize = static_cast<uint64_t>(storedMeta.size());
    hdr.metaRawSize = static_cast<uint64_t>(rawMeta.size());

    // Reserve header space
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.write(storedMeta);

    // Prepare blob payloads & write sequentially
    std::vector<BlobIndexEntry> indexEntries;
    indexEntries.reserve(embeddedHashes.size());

    for (const QString& hash : embeddedHashes) {
        QByteArray bytes = media.readEncodedBytes(hash);
        if (bytes.isEmpty()) continue;

        const MediaInfo mi = media.info(hash);
        QByteArray payload = bytes;
        uint32_t codec = 0;
        if (shouldCompressBlob(mi.format) && bytes.size() > 512) {
            QByteArray comp = zlibCompressFast(bytes);
            if (!comp.isEmpty() && comp.size() < bytes.size()) {
                payload = std::move(comp);
                codec = 1;
            }
        }

        BlobIndexEntry entry{};
        const QByteArray hexLatin = hash.toLatin1();
        std::memcpy(entry.hashHex, hexLatin.constData(),
                    std::min<size_t>(sizeof(entry.hashHex), static_cast<size_t>(hexLatin.size())));
        entry.offset = static_cast<uint64_t>(out.pos());
        entry.storedSize = static_cast<uint64_t>(payload.size());
        entry.rawSize = static_cast<uint64_t>(bytes.size());
        entry.codec = codec;
        entry.width = static_cast<uint32_t>(std::max(0, mi.pixelSize.width()));
        entry.height = static_cast<uint32_t>(std::max(0, mi.pixelSize.height()));
        entry.flags = (mi.isAnimated ? 1u : 0u) | (mi.isVector ? 2u : 0u);
        std::memcpy(entry.format, mi.format.constData(),
                    std::min<size_t>(sizeof(entry.format), static_cast<size_t>(mi.format.size())));

        if (out.write(payload) != payload.size()) {
            out.close();
            QFile::remove(tmpPath);
            if (errorOut) *errorOut = QStringLiteral("Disk write failed while saving blobs.");
            return false;
        }
        indexEntries.push_back(entry);
    }

    hdr.indexOffset = static_cast<uint64_t>(out.pos());
    hdr.blobCount = static_cast<uint64_t>(indexEntries.size());
    if (!indexEntries.empty()) {
        const qint64 indexBytes = static_cast<qint64>(indexEntries.size() * sizeof(BlobIndexEntry));
        if (out.write(reinterpret_cast<const char*>(indexEntries.data()), indexBytes) != indexBytes) {
            out.close();
            QFile::remove(tmpPath);
            if (errorOut) *errorOut = QStringLiteral("Disk write failed while writing blob index.");
            return false;
        }
    }

    // Rewrite finalized header at offset 0
    out.seek(0);
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.flush();
    out.close();

    // Atomic replace
    QFile::remove(filePath);
    if (!QFile::rename(tmpPath, filePath)) {
        QFile::remove(tmpPath);
        if (errorOut) *errorOut = QStringLiteral("Failed to atomically move saved board into place.");
        return false;
    }

    // Re-map the newly written file so memory-backed blobs become zero-RAM mmap slices
    auto backing = std::make_shared<MappedBoardBacking>();
    if (backing->openAndMap(filePath)) {
        for (const auto& entry : indexEntries) {
            const QString hash = QString::fromLatin1(entry.hashHex, 64);
            MediaInfo mi;
            mi.hash = hash;
            mi.pixelSize = QSize(static_cast<int>(entry.width), static_cast<int>(entry.height));
            mi.format = QByteArray(entry.format, static_cast<qsizetype>(strnlen(entry.format, 8)));
            mi.isAnimated = (entry.flags & 1u) != 0;
            mi.isVector = (entry.flags & 2u) != 0;
            mi.byteSize = entry.rawSize;
            media.registerMappedSlice(hash, backing, entry.offset, entry.storedSize,
                                      entry.rawSize, entry.codec, mi);
        }
    }
    return true;
}

BoardLoadResult BoardFormat::load(const QString& filePath, Scene& scene, MediaStore& media) {
    BoardLoadResult res;
    auto backing = std::make_shared<MappedBoardBacking>();
    if (!backing->openAndMap(filePath)) {
        res.error = QStringLiteral("Failed to open or mmap board file: %1").arg(filePath);
        return res;
    }
    if (backing->mappedSize < static_cast<qint64>(sizeof(FileHeader))) {
        res.error = QStringLiteral("Board file is truncated.");
        return res;
    }

    FileHeader hdr{};
    std::memcpy(&hdr, backing->mappedPtr, sizeof(hdr));
    if (std::memcmp(hdr.magic, kMagic, 8) != 0) {
        res.error = QStringLiteral("Invalid .pclone file magic.");
        return res;
    }
    if (hdr.version != kVersion) {
        res.error = QStringLiteral("Unsupported .pclone version: %1").arg(hdr.version);
        return res;
    }
    if (hdr.metaOffset + hdr.metaStoredSize > static_cast<uint64_t>(backing->mappedSize)) {
        res.error = QStringLiteral("Corrupt metadata offset in .pclone file.");
        return res;
    }

    QByteArray metaJson;
    const uchar* metaPtr = backing->mappedPtr + hdr.metaOffset;
    if (hdr.flags & 1u) {
        metaJson = zlibDecompressExact(metaPtr, hdr.metaStoredSize, hdr.metaRawSize);
    } else {
        metaJson = QByteArray(reinterpret_cast<const char*>(metaPtr),
                              static_cast<qsizetype>(hdr.metaStoredSize));
    }

    QJsonParseError jerr;
    const QJsonDocument doc = QJsonDocument::fromJson(metaJson, &jerr);
    if (jerr.error != QJsonParseError::NoError || !doc.isObject()) {
        res.error = QStringLiteral("Invalid board metadata JSON: %1").arg(jerr.errorString());
        return res;
    }

    // Register zero-copy mmap slices from blob index
    const uint64_t indexBytes = hdr.blobCount * sizeof(BlobIndexEntry);
    if (hdr.blobCount > 0 && hdr.indexOffset + indexBytes <= static_cast<uint64_t>(backing->mappedSize)) {
        const auto* entries = reinterpret_cast<const BlobIndexEntry*>(backing->mappedPtr + hdr.indexOffset);
        for (uint64_t i = 0; i < hdr.blobCount; ++i) {
            const auto& e = entries[i];
            if (e.offset + e.storedSize > static_cast<uint64_t>(backing->mappedSize)) continue;
            const QString hash = QString::fromLatin1(e.hashHex, 64);
            MediaInfo mi;
            mi.hash = hash;
            mi.pixelSize = QSize(static_cast<int>(e.width), static_cast<int>(e.height));
            mi.format = QByteArray(e.format, static_cast<qsizetype>(strnlen(e.format, 8)));
            mi.isAnimated = (e.flags & 1u) != 0;
            mi.isVector = (e.flags & 2u) != 0;
            mi.byteSize = e.rawSize;
            media.registerMappedSlice(hash, backing, e.offset, e.storedSize, e.rawSize, e.codec, mi);
        }
    }

    scene.clear();
    const QJsonObject root = doc.object();

    const QJsonObject camObj = root.value("camera").toObject();
    res.camera.center = {camObj.value("cx").toDouble(0.0), camObj.value("cy").toDouble(0.0)};
    res.camera.zoom = std::clamp(camObj.value("zoom").toDouble(1.0), 0.01, 64.0);
    res.camera.flipBoardH = camObj.value("flipBoardH").toBool(false);
    res.camera.globalGrayscale = camObj.value("globalGrayscale").toBool(false);

    const QJsonObject sceneObj = root.value("scene").toObject();
    scene.setBgMode(static_cast<CanvasBgMode>(std::clamp(sceneObj.value("bgMode").toInt(0), 0, 3)));
    if (sceneObj.contains("customBgColor")) {
        scene.setCustomBgColor(QColor(sceneObj.value("customBgColor").toString()));
    }
    scene.setBgOpacity(static_cast<float>(sceneObj.value("bgOpacity").toDouble(1.0)));
    scene.setGridMode(static_cast<GridMode>(std::clamp(sceneObj.value("gridMode").toInt(1), 0, 2)));
    scene.setCanvasLocked(sceneObj.value("canvasLocked").toBool(false));

    const QJsonArray itemsArr = root.value("items").toArray();
    for (const auto& v : itemsArr) {
        SceneItem it = deserializeItem(v.toObject());
        if (it.type == ItemType::Image && it.linked && !it.sourcePath.isEmpty()) {
            if (QFileInfo::exists(it.sourcePath)) {
                MediaInfo mi;
                mi.hash = it.mediaHash;
                mi.pixelSize = it.pixelSize;
                mi.isAnimated = it.isAnimated;
                mi.isVector = it.isVector;
                media.registerLinkedPath(it.mediaHash, it.sourcePath, mi);
            } else {
                res.missingLinkedFiles++;
            }
        }
        scene.addItem(std::move(it));
        res.loadedItems++;
    }

    res.ok = true;
    return res;
}

} // namespace pureclone
