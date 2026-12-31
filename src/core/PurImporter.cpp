#include "PurImporter.h"

#include "LayoutEngine.h"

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

uint32_t readBE32(const uchar* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint32_t readLE32(const uchar* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint16_t readBE16(const uchar* p) {
    return static_cast<uint16_t>((uint16_t(p[0]) << 8) | uint16_t(p[1]));
}

// Attempt zlib inflate starting at raw[pos], returning decompressed bytes and consumed input length
QByteArray tryInflateAt(const uchar* data, size_t totalLen, size_t pos, size_t& consumedOut) {
    consumedOut = 0;
    if (pos + 6 >= totalLen) return {};
    const uchar cmf = data[pos];
    const uchar flg = data[pos + 1];
    if ((cmf & 0x0F) != 8 || (cmf >> 4) > 7) return {};
    if (((uint16_t(cmf) << 8) | flg) % 31 != 0) return {};

    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data + pos));
    zs.avail_in = static_cast<uInt>(std::min<size_t>(totalLen - pos, 64ULL << 20));
    if (inflateInit(&zs) != Z_OK) return {};

    QByteArray out;
    constexpr size_t kChunk = 65536;
    constexpr size_t kMaxOut = 128ULL << 20;
    uchar buf[kChunk];
    int rc = Z_OK;
    while (rc == Z_OK && static_cast<size_t>(out.size()) < kMaxOut) {
        zs.next_out = buf;
        zs.avail_out = kChunk;
        rc = inflate(&zs, Z_NO_FLUSH);
        const size_t produced = kChunk - zs.avail_out;
        if (produced > 0) {
            out.append(reinterpret_cast<const char*>(buf), static_cast<qsizetype>(produced));
        }
    }
    const size_t totalIn = zs.total_in;
    inflateEnd(&zs);
    if (rc == Z_STREAM_END && !out.isEmpty()) {
        consumedOut = totalIn;
        return out;
    }
    return {};
}

// Extract all embedded PNG/JPEG/WebP/GIF/BMP payloads from a byte buffer
void scanEmbeddedImages(const QByteArray& buf,
                        std::vector<QByteArray>& outImages,
                        std::unordered_set<QString>& seenHashes) {
    const auto* d = reinterpret_cast<const uchar*>(buf.constData());
    const size_t n = static_cast<size_t>(buf.size());

    auto addCandidate = [&](size_t start, size_t len) {
        if (len < 32 || start + len > n) return;
        QByteArray slice(reinterpret_cast<const char*>(d + start), static_cast<qsizetype>(len));
        const QString h = MediaStore::sha256Hex(slice);
        if (seenHashes.insert(h).second) {
            outImages.push_back(std::move(slice));
        }
    };

    size_t i = 0;
    while (i + 16 < n) {
        // 1. PNG: 89 50 4E 47 0D 0A 1A 0A ... IEND (49 45 4E 44) + 4 byte CRC
        if (d[i] == 0x89 && d[i + 1] == 'P' && d[i + 2] == 'N' && d[i + 3] == 'G' &&
            d[i + 4] == 0x0D && d[i + 5] == 0x0A && d[i + 6] == 0x1A && d[i + 7] == 0x0A) {
            size_t p = i + 8;
            bool ok = false;
            while (p + 12 <= n) {
                const uint32_t chunkLen = readBE32(d + p);
                const bool isIend = (d[p + 4] == 'I' && d[p + 5] == 'E' && d[p + 6] == 'N' && d[p + 7] == 'D');
                const size_t nextP = p + 12ULL + chunkLen;
                if (nextP > n) break;
                p = nextP;
                if (isIend) {
                    ok = true;
                    break;
                }
            }
            if (ok) {
                addCandidate(i, p - i);
                i = p;
                continue;
            }
        }

        // 2. JPEG: FF D8 FF ... marker walk to FF D9
        if (d[i] == 0xFF && d[i + 1] == 0xD8 && d[i + 2] == 0xFF &&
            (d[i + 3] == 0xE0 || d[i + 3] == 0xE1 || d[i + 3] == 0xE2 || d[i + 3] == 0xDB || d[i + 3] == 0xC0)) {
            size_t p = i + 2;
            bool ok = false;
            while (p + 2 <= n) {
                if (d[p] != 0xFF) {
                    ++p;
                    continue;
                }
                while (p < n && d[p] == 0xFF) ++p;
                if (p >= n) break;
                const uchar marker = d[p++];
                if (marker == 0xD9) { // EOI
                    ok = true;
                    break;
                }
                if (marker == 0x00 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) {
                    continue;
                }
                if (marker == 0xDA) { // Start of Scan: entropy-coded data until non-stuffed FF xx
                    if (p + 2 > n) break;
                    const uint16_t sosLen = readBE16(d + p);
                    p += sosLen;
                    while (p + 1 < n) {
                        if (d[p] == 0xFF && d[p + 1] != 0x00 && !(d[p + 1] >= 0xD0 && d[p + 1] <= 0xD7)) {
                            break;
                        }
                        ++p;
                    }
                    continue;
                }
                if (p + 2 > n) break;
                const uint16_t segLen = readBE16(d + p);
                if (segLen < 2 || p + segLen > n) break;
                p += segLen;
            }
            if (ok && (p - i) >= 128) {
                addCandidate(i, p - i);
                i = p;
                continue;
            }
        }

        // 3. WebP: "RIFF" <le32 size> "WEBP"
        if (d[i] == 'R' && d[i + 1] == 'I' && d[i + 2] == 'F' && d[i + 3] == 'F' &&
            d[i + 8] == 'W' && d[i + 9] == 'E' && d[i + 10] == 'B' && d[i + 11] == 'P') {
            const uint64_t riffLen = uint64_t(readLE32(d + i + 4)) + 8ULL;
            if (riffLen >= 20 && i + riffLen <= n) {
                addCandidate(i, static_cast<size_t>(riffLen));
                i += static_cast<size_t>(riffLen);
                continue;
            }
        }

        // 4. GIF87a / GIF89a
        if (d[i] == 'G' && d[i + 1] == 'I' && d[i + 2] == 'F' && d[i + 3] == '8' &&
            (d[i + 4] == '7' || d[i + 4] == '9') && d[i + 5] == 'a') {
            // Walk forward to trailer 0x3B using MediaStore::probeBytes sanity
            size_t p = i + 13;
            if (p < n) {
                const uchar packed = d[i + 10];
                if (packed & 0x80) {
                    p += 3ULL * (1ULL << ((packed & 0x07) + 1));
                }
                bool ok = false;
                while (p < n) {
                    const uchar b = d[p++];
                    if (b == 0x3B) { ok = true; break; }
                    if (b == 0x21) { // Extension block
                        if (p >= n) break;
                        ++p; // label
                        while (p < n && d[p] != 0) p += 1 + d[p];
                        if (p < n) ++p;
                    } else if (b == 0x2C) { // Image descriptor
                        if (p + 9 > n) break;
                        const uchar lp = d[p + 8];
                        p += 9;
                        if (lp & 0x80) p += 3ULL * (1ULL << ((lp & 0x07) + 1));
                        if (p >= n) break;
                        ++p; // LZW min code size
                        while (p < n && d[p] != 0) p += 1 + d[p];
                        if (p < n) ++p;
                    } else {
                        break;
                    }
                }
                if (ok && p - i >= 32) {
                    addCandidate(i, p - i);
                    i = p;
                    continue;
                }
            }
        }

        // 5. BMP: "BM" <le32 fileSize> 00 00 00 00
        if (d[i] == 'B' && d[i + 1] == 'M' && d[i + 6] == 0 && d[i + 7] == 0 &&
            d[i + 8] == 0 && d[i + 9] == 0) {
            const uint32_t bmpSize = readLE32(d + i + 2);
            const uint32_t dibSize = readLE32(d + i + 14);
            if (bmpSize >= 64 && (dibSize == 40 || dibSize == 108 || dibSize == 124) &&
                i + bmpSize <= n) {
                addCandidate(i, bmpSize);
                i += bmpSize;
                continue;
            }
        }

        ++i;
    }
}

// Attempt structured PureRef JSON/text note & transform recovery from decompressed metadata
struct RecoveredItemMeta {
    double x = 0.0;
    double y = 0.0;
    double scale = 1.0;
    double rot = 0.0;
    bool flipH = false;
    float opacity = 1.0f;
    bool hasTransform = false;
};

void tryExtractStructuredJson(const QByteArray& buf,
                              std::vector<RecoveredItemMeta>& metas,
                              std::vector<std::pair<QPointF, QString>>& notes) {
    // Check if any embedded JSON block describes PureRef items/notes
    qsizetype pos = buf.indexOf("{\"");
    while (pos >= 0 && pos < buf.size()) {
        // Attempt parse from pos up to matching brace
        int depth = 0;
        bool inStr = false;
        qsizetype end = -1;
        for (qsizetype i = pos; i < buf.size() && (i - pos) < (4 << 20); ++i) {
            const char c = buf[i];
            if (c == '"' && (i == 0 || buf[i - 1] != '\\')) inStr = !inStr;
            if (inStr) continue;
            if (c == '{') ++depth;
            else if (c == '}') {
                --depth;
                if (depth == 0) { end = i; break; }
            }
        }
        if (end > pos) {
            const QJsonDocument doc = QJsonDocument::fromJson(buf.mid(pos, end - pos + 1));
            if (doc.isObject()) {
                const QJsonObject obj = doc.object();
                if (obj.contains("items") && obj.value("items").isArray()) {
                    for (const auto& v : obj.value("items").toArray()) {
                        const QJsonObject io = v.toObject();
                        if (io.contains("text") && !io.value("text").toString().isEmpty()) {
                            notes.emplace_back(
                                QPointF(io.value("x").toDouble(), io.value("y").toDouble()),
                                io.value("text").toString());
                        } else if (io.contains("x") && io.contains("y")) {
                            RecoveredItemMeta m;
                            m.x = io.value("x").toDouble();
                            m.y = io.value("y").toDouble();
                            m.scale = std::max(0.01, io.value("scale").toDouble(1.0));
                            m.rot = io.value("rotation").toDouble(0.0);
                            m.flipH = io.value("flipH").toBool(false);
                            m.opacity = static_cast<float>(std::clamp(io.value("opacity").toDouble(1.0), 0.05, 1.0));
                            m.hasTransform = true;
                            metas.push_back(m);
                        }
                    }
                }
            }
            pos = buf.indexOf("{\"", end + 1);
        } else {
            break;
        }
    }
}

} // namespace

PurImportResult PurImporter::importFile(const QString& filePath, Scene& scene, MediaStore& media) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        PurImportResult r;
        r.error = QStringLiteral("Cannot open .pur file: %1").arg(f.errorString());
        return r;
    }
    return importBytes(f.readAll(), QFileInfo(filePath).completeBaseName(), scene, media);
}

PurImportResult PurImporter::importBytes(const QByteArray& rawBytes,
                                         const QString& sourceName,
                                         Scene& scene,
                                         MediaStore& media) {
    PurImportResult res;
    if (rawBytes.size() < 16) {
        res.error = QStringLiteral("File is too small to be a valid PureRef .pur board.");
        return res;
    }

    std::vector<QByteArray> extractedImages;
    std::unordered_set<QString> seenHashes;
    std::vector<RecoveredItemMeta> recoveredMetas;
    std::vector<std::pair<QPointF, QString>> recoveredNotes;

    // 1. Scan raw payload directly for embedded uncompressed/standard image streams
    scanEmbeddedImages(rawBytes, extractedImages, seenHashes);
    tryExtractStructuredJson(rawBytes, recoveredMetas, recoveredNotes);

    // 2. Scan for zlib / Qt qCompress streams inside the .pur container (PureRef 1.x & 2.x)
    const auto* d = reinterpret_cast<const uchar*>(rawBytes.constData());
    const size_t n = static_cast<size_t>(rawBytes.size());
    for (size_t pos = 0; pos + 8 < n; ++pos) {
        // Common zlib headers: 0x78 followed by 0x01, 0x5E, 0x9C, 0xDA
        if (d[pos] == 0x78 &&
            (d[pos + 1] == 0x9C || d[pos + 1] == 0xDA || d[pos + 1] == 0x01 || d[pos + 1] == 0x5E)) {
            size_t consumed = 0;
            QByteArray inflated = tryInflateAt(d, n, pos, consumed);
            if (!inflated.isEmpty() && consumed > 8) {
                scanEmbeddedImages(inflated, extractedImages, seenHashes);
                tryExtractStructuredJson(inflated, recoveredMetas, recoveredNotes);
                pos += consumed - 1;
            }
        }
    }

    if (extractedImages.empty() && recoveredNotes.empty()) {
        res.error = QStringLiteral("No readable images or notes found inside .pur file.");
        return res;
    }

    scene.clear();
    std::vector<ItemId> addedImageIds;

    for (size_t idx = 0; idx < extractedImages.size(); ++idx) {
        const MediaInfo mi = media.registerBytes(extractedImages[idx]);
        if (!mi.pixelSize.isValid() || mi.pixelSize.isEmpty()) {
            continue;
        }
        SceneItem item;
        item.type = ItemType::Image;
        item.mediaHash = mi.hash;
        item.pixelSize = mi.pixelSize;
        item.isAnimated = mi.isAnimated;
        item.isVector = mi.isVector;
        item.name = QStringLiteral("%1_%2").arg(sourceName).arg(idx + 1, 3, 10, QLatin1Char('0'));

        if (idx < recoveredMetas.size() && recoveredMetas[idx].hasTransform) {
            const auto& m = recoveredMetas[idx];
            item.transform.pos = {m.x, m.y};
            item.transform.scaleX = m.scale;
            item.transform.scaleY = m.scale;
            item.transform.rotationDeg = m.rot;
            item.flipH = m.flipH;
            item.opacity = m.opacity;
            res.preservedLayout = true;
        }
        const auto& added = scene.addItem(std::move(item));
        addedImageIds.push_back(added.id);
        res.importedImages++;
    }

    for (const auto& [pt, text] : recoveredNotes) {
        SceneItem note;
        note.type = ItemType::Note;
        note.text = text;
        note.name = text.left(28).simplified();
        note.transform.pos = pt;
        scene.addItem(std::move(note));
        res.importedNotes++;
    }

    // If .pur used an opaque layout header without preserved positions, auto-pack nicely!
    if (!res.preservedLayout && addedImageIds.size() > 1) {
        const auto packed = LayoutEngine::arrange(scene, addedImageIds, ArrangeMode::OptimalPack, 16.0);
        LayoutEngine::applySnapshot(scene, packed);
        res.warning = QStringLiteral("Recovered %1 images from .pur and arranged with Optimal Pack.")
            .arg(res.importedImages);
    }

    res.ok = (res.importedImages > 0 || res.importedNotes > 0);
    return res;
}

} // namespace pureclone
