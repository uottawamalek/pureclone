#pragma once

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QMutex>
#include <QSize>
#include <QString>

#include <cstdint>
#include <memory>
#include <unordered_map>

namespace pureclone {

struct MediaInfo {
    QString hash;          // SHA-256 hex
    QSize pixelSize;       // Post-EXIF oriented dimensions
    QByteArray format;     // e.g. "png", "jpeg", "webp", "gif", "svg"
    bool isAnimated = false;
    bool isVector = false;
    uint64_t byteSize = 0;
};

// Keeps an open QFile + mmap pointer alive for zero-copy lazy reads from .pclone boards
struct MappedBoardBacking {
    QString filePath;
    QFile file;
    const uchar* mappedPtr = nullptr;
    qint64 mappedSize = 0;

    ~MappedBoardBacking();
    bool openAndMap(const QString& path);
};

class MediaStore {
public:
    MediaStore() = default;

    // Register raw encoded image bytes (PNG/JPEG/WebP/GIF/SVG/etc.); deduplicates by SHA-256
    MediaInfo registerBytes(const QByteArray& encoded, const QString& hintPath = {});

    // Register an already-decoded QImage (e.g. from clipboard paste); encodes to fast PNG/WebP
    MediaInfo registerImage(const QImage& image, const QString& hintName = {});

    // Register a file on disk: if linked==true, only probes header (zero copy!); else reads & embeds
    MediaInfo registerFile(const QString& filePath, bool linked = false);

    // Register a zero-copy slice inside a memory-mapped .pclone board file
    void registerMappedSlice(const QString& hash,
                             std::shared_ptr<MappedBoardBacking> backing,
                             uint64_t offset,
                             uint64_t storedSize,
                             uint64_t rawSize,
                             uint32_t codec,
                             const MediaInfo& info);

    // Register a linked file entry directly (when loading a .pclone board with linked items)
    void registerLinkedPath(const QString& hash, const QString& diskPath, const MediaInfo& info);

    // Thread-safe retrieval of encoded image bytes (handles embedded, mmap+optional zlib, or linked disk file)
    [[nodiscard]] QByteArray readEncodedBytes(const QString& hash, const QString& fallbackDiskPath = {}) const;

    // Thread-safe metadata lookup
    [[nodiscard]] bool hasMedia(const QString& hash) const;
    [[nodiscard]] MediaInfo info(const QString& hash) const;

    // Remove unreferenced hashes to free memory
    void pruneUnused(const std::vector<QString>& usedHashes);
    void clear();

    // Fast header probe without full image decode
    static MediaInfo probeBytes(const QByteArray& encoded, const QString& hintPath = {});
    static MediaInfo probeFile(const QString& filePath);
    static QString sha256Hex(const QByteArray& data);

private:
    struct Entry {
        MediaInfo info;
        QByteArray memoryBytes; // Non-empty for embedded in-memory blobs
        QString linkedPath;     // Non-empty for linked files

        // Optional mmap slice (zero RAM until read!)
        std::shared_ptr<MappedBoardBacking> backing;
        uint64_t mapOffset = 0;
        uint64_t mapStoredSize = 0;
        uint64_t mapRawSize = 0;
        uint32_t mapCodec = 0; // 0 = raw encoded bytes, 1 = zlib
    };

    mutable QMutex mutex_;
    std::unordered_map<QString, Entry> entries_;
};

} // namespace pureclone
