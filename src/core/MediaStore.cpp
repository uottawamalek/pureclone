#include "MediaStore.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QImageReader>
#include <QSvgRenderer>

#include <zlib.h>
#include <unordered_set>

namespace pureclone {

namespace {

bool isSvgHint(const QString& path, const QByteArray& bytes) {
    if (path.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive) ||
        path.endsWith(QStringLiteral(".svgz"), Qt::CaseInsensitive)) {
        return true;
    }
    const QByteArray head = bytes.left(512).trimmed();
    return head.contains("<svg") || (head.startsWith("<?xml") && bytes.left(2048).contains("<svg"));
}

QByteArray zlibDecompress(const uchar* src, uint64_t srcLen, uint64_t rawLen) {
    if (!src || srcLen == 0 || rawLen == 0 || rawLen > (1ULL << 30)) {
        return {};
    }
    QByteArray out(static_cast<qsizetype>(rawLen), Qt::Uninitialized);
    uLongf destLen = static_cast<uLongf>(rawLen);
    const int rc = uncompress(reinterpret_cast<Bytef*>(out.data()), &destLen,
                              reinterpret_cast<const Bytef*>(src), static_cast<uLong>(srcLen));
    if (rc != Z_OK) {
        return {};
    }
    out.resize(static_cast<qsizetype>(destLen));
    return out;
}

} // namespace

MappedBoardBacking::~MappedBoardBacking() {
    if (mappedPtr && file.isOpen()) {
        file.unmap(const_cast<uchar*>(mappedPtr));
    }
}

bool MappedBoardBacking::openAndMap(const QString& path) {
    filePath = path;
    file.setFileName(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    mappedSize = file.size();
    if (mappedSize <= 0) {
        return false;
    }
    mappedPtr = file.map(0, mappedSize);
    return mappedPtr != nullptr;
}

QString MediaStore::sha256Hex(const QByteArray& data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

MediaInfo MediaStore::probeBytes(const QByteArray& encoded, const QString& hintPath) {
    MediaInfo mi;
    mi.byteSize = static_cast<uint64_t>(encoded.size());
    mi.hash = sha256Hex(encoded);

    if (isSvgHint(hintPath, encoded)) {
        QSvgRenderer svg(encoded);
        if (svg.isValid()) {
            mi.isVector = true;
            mi.format = QByteArrayLiteral("svg");
            QSize def = svg.defaultSize();
            if (!def.isValid() || def.isEmpty()) def = QSize(512, 512);
            mi.pixelSize = def;
            return mi;
        }
    }

    QBuffer buf;
    buf.setData(encoded);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    reader.setAutoTransform(true);
    mi.format = reader.format().toLower();
    mi.isAnimated = reader.supportsAnimation() && (reader.imageCount() > 1 || mi.format == "gif" || mi.format == "webp");
    if (mi.format == "webp" && reader.imageCount() <= 1) {
        mi.isAnimated = false;
    }

    QSize sz = reader.size();
    if (sz.isValid() && !sz.isEmpty()) {
        const auto xform = reader.transformation();
        if (xform & QImageIOHandler::TransformationRotate90) {
            sz.transpose();
        }
        mi.pixelSize = sz;
    } else {
        // Fallback decode if header didn't report size
        QImage img = reader.read();
        if (!img.isNull()) {
            mi.pixelSize = img.size();
        }
    }
    return mi;
}

MediaInfo MediaStore::probeFile(const QString& filePath) {
    MediaInfo mi;
    QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) {
        return mi;
    }
    mi.byteSize = static_cast<uint64_t>(fi.size());
    // Fast deterministic key for linked files: hash of canonical path + size + mtime
    const QByteArray keyData = QStringLiteral("linked:%1:%2:%3")
        .arg(fi.canonicalFilePath())
        .arg(fi.size())
        .arg(fi.lastModified().toMSecsSinceEpoch())
        .toUtf8();
    mi.hash = sha256Hex(keyData);

    if (filePath.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive)) {
        QSvgRenderer svg(filePath);
        if (svg.isValid()) {
            mi.isVector = true;
            mi.format = QByteArrayLiteral("svg");
            QSize def = svg.defaultSize();
            mi.pixelSize = (def.isValid() && !def.isEmpty()) ? def : QSize(512, 512);
            return mi;
        }
    }

    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    mi.format = reader.format().toLower();
    mi.isAnimated = reader.supportsAnimation() && reader.imageCount() > 1;
    QSize sz = reader.size();
    if (sz.isValid() && !sz.isEmpty()) {
        if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
            sz.transpose();
        }
        mi.pixelSize = sz;
    }
    return mi;
}

MediaInfo MediaStore::registerBytes(const QByteArray& encoded, const QString& hintPath) {
    MediaInfo mi = probeBytes(encoded, hintPath);
    if (!mi.pixelSize.isValid() || mi.pixelSize.isEmpty()) {
        return {};
    }
    QMutexLocker lock(&mutex_);
    auto& entry = entries_[mi.hash];
    entry.info = mi;
    if (entry.memoryBytes.isEmpty()) {
        entry.memoryBytes = encoded;
    }
    return mi;
}

MediaInfo MediaStore::registerImage(const QImage& image, const QString& hintName) {
    if (image.isNull()) {
        return {};
    }
    QByteArray encoded;
    QBuffer buf(&encoded);
    buf.open(QIODevice::WriteOnly);
    // PNG is lossless and fast with zlib-ng; preserves alpha cleanly
    image.save(&buf, "PNG", 30);
    return registerBytes(encoded, hintName);
}

MediaInfo MediaStore::registerFile(const QString& filePath, bool linked) {
    if (linked) {
        MediaInfo mi = probeFile(filePath);
        if (!mi.pixelSize.isValid() || mi.pixelSize.isEmpty()) {
            return {};
        }
        QMutexLocker lock(&mutex_);
        auto& entry = entries_[mi.hash];
        entry.info = mi;
        entry.linkedPath = filePath;
        return mi;
    }

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray bytes = f.readAll();
    if (bytes.isEmpty()) {
        return {};
    }
    return registerBytes(bytes, filePath);
}

void MediaStore::registerMappedSlice(const QString& hash,
                                     std::shared_ptr<MappedBoardBacking> backing,
                                     uint64_t offset,
                                     uint64_t storedSize,
                                     uint64_t rawSize,
                                     uint32_t codec,
                                     const MediaInfo& info) {
    QMutexLocker lock(&mutex_);
    Entry entry;
    entry.info = info;
    entry.info.hash = hash;
    entry.backing = std::move(backing);
    entry.mapOffset = offset;
    entry.mapStoredSize = storedSize;
    entry.mapRawSize = rawSize;
    entry.mapCodec = codec;
    entries_[hash] = std::move(entry);
}

void MediaStore::registerLinkedPath(const QString& hash, const QString& diskPath, const MediaInfo& info) {
    QMutexLocker lock(&mutex_);
    Entry entry;
    entry.info = info;
    entry.info.hash = hash;
    entry.linkedPath = diskPath;
    entries_[hash] = std::move(entry);
}

QByteArray MediaStore::readEncodedBytes(const QString& hash, const QString& fallbackDiskPath) const {
    Entry copy;
    {
        QMutexLocker lock(&mutex_);
        auto it = entries_.find(hash);
        if (it != entries_.end()) {
            copy = it->second;
        }
    }

    if (!copy.memoryBytes.isEmpty()) {
        return copy.memoryBytes;
    }
    if (copy.backing && copy.backing->mappedPtr &&
        copy.mapOffset + copy.mapStoredSize <= static_cast<uint64_t>(copy.backing->mappedSize)) {
        const uchar* ptr = copy.backing->mappedPtr + copy.mapOffset;
        if (copy.mapCodec == 1) {
            return zlibDecompress(ptr, copy.mapStoredSize, copy.mapRawSize);
        }
        return QByteArray(reinterpret_cast<const char*>(ptr), static_cast<qsizetype>(copy.mapStoredSize));
    }

    const QString path = !copy.linkedPath.isEmpty() ? copy.linkedPath : fallbackDiskPath;
    if (!path.isEmpty()) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            return f.readAll();
        }
    }
    return {};
}

bool MediaStore::hasMedia(const QString& hash) const {
    QMutexLocker lock(&mutex_);
    return entries_.contains(hash);
}

MediaInfo MediaStore::info(const QString& hash) const {
    QMutexLocker lock(&mutex_);
    auto it = entries_.find(hash);
    if (it != entries_.end()) {
        return it->second.info;
    }
    return {};
}

void MediaStore::pruneUnused(const std::vector<QString>& usedHashes) {
    std::unordered_set<QString> keep(usedHashes.begin(), usedHashes.end());
    QMutexLocker lock(&mutex_);
    for (auto it = entries_.begin(); it != entries_.end(); ) {
        if (!keep.contains(it->first)) {
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
}

void MediaStore::clear() {
    QMutexLocker lock(&mutex_);
    entries_.clear();
}

} // namespace pureclone
