#pragma once

#include "core/MediaStore.h"
#include "core/SceneItem.h"
#include "core/Types.h"

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QOpenGLExtraFunctions>
#include <QThreadPool>

#include <cstdint>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pureclone {

struct TextureBinding {
    GLuint textureId = 0;
    QSize texSize;
    bool isProxy = false;
    bool isLoading = false;
    int animFrameCount = 1;
    int animCurrentDelayMs = 100;
};

struct CacheStats {
    uint64_t fullVramBytes = 0;
    uint64_t proxyVramBytes = 0;
    uint64_t budgetBytes = 768ULL * 1024ULL * 1024ULL;
    int residentFullCount = 0;
    int residentProxyCount = 0;
    int pendingDecodeCount = 0;
    int pendingUploadCount = 0;
};

class TextureCache : public QObject {
    Q_OBJECT
public:
    explicit TextureCache(MediaStore& mediaStore, QObject* parent = nullptr);
    ~TextureCache() override;

    void initializeGL(QOpenGLExtraFunctions* gl);
    void releaseAllGL(QOpenGLExtraFunctions* gl);

    void setVramBudgetMB(int mb);
    [[nodiscard]] int vramBudgetMB() const { return static_cast<int>(vramBudgetBytes_ / (1024ULL * 1024ULL)); }

    void beginFrame();

    // Upload decoded payloads within frame time budget (ms). Returns true if more remain.
    bool processPendingUploads(QOpenGLExtraFunctions* gl, double budgetMs = 4.0);

    // Retrieve GPU texture for an ImageItem (triggers async decode if missing or SVG needs higher res)
    TextureBinding acquireImage(const SceneItem& item,
                                float screenPixelSize,
                                bool visibleInViewport);

    // Retrieve GPU texture for a NoteItem (re-baked cleanly when text/theme changes)
    TextureBinding acquireNote(QOpenGLExtraFunctions* gl,
                               const SceneItem& note,
                               const ThemePalette& theme);

    // Evict least-recently-used off-screen full-res textures if over VRAM budget
    void evictIfOverBudget(QOpenGLExtraFunctions* gl);

    // Advance animated image frame timers; returns true if any animated image needs a repaint
    bool advanceAnimations(std::vector<SceneItem>& items, double deltaMs);

    // Clear cached note textures (e.g., on theme change)
    void invalidateNotes(QOpenGLExtraFunctions* gl);

    [[nodiscard]] CacheStats stats() const;

    // Decode raw bytes off the GL thread (public for unit testing)
    struct DecodedFrame {
        QImage rgba;
        int delayMs = 100;
    };
    struct DecodedPayload {
        QString hash;
        int svgTargetPx = 0; // >0 for SVG rasterizations
        QImage fullRgba;
        QImage proxyRgba;
        std::vector<DecodedFrame> animFrames;
        bool failed = false;
    };
    static DecodedPayload decodeEncodedMedia(const QString& hash,
                                             const QByteArray& bytes,
                                             int maxTexDim,
                                             int svgTargetPx = 0);

signals:
    void textureReady();

private:
    struct AnimGpuFrame {
        GLuint texId = 0;
        QSize size;
        int delayMs = 100;
        uint64_t vramBytes = 0;
    };

    struct Slot {
        GLuint fullTex = 0;
        QSize fullSize;
        uint64_t fullBytes = 0;

        GLuint proxyTex = 0;
        QSize proxySize;
        uint64_t proxyBytes = 0;

        std::vector<AnimGpuFrame> animFrames;
        int svgBakedPx = 0;

        uint64_t lastUsedFrame = 0;
        bool decodeInFlight = false;
        bool decodeFailed = false;
    };

    struct NoteSlot {
        GLuint texId = 0;
        QSize size;
        uint64_t revision = 0;
        QString themeSig;
        uint64_t lastUsedFrame = 0;
    };

    void scheduleDecode(const QString& hash, const QString& fallbackPath,
                        int svgTargetPx, int priority);
    GLuint uploadRgbaTexture(QOpenGLExtraFunctions* gl, const QImage& rgba,
                             bool generateMipmaps, uint64_t* bytesOut);

    MediaStore& mediaStore_;
    QThreadPool decodePool_;

    int maxTextureSize_ = 4096;
    float maxAnisotropy_ = 1.0f;
    bool hasAnisotropy_ = false;

    uint64_t vramBudgetBytes_ = 768ULL * 1024ULL * 1024ULL;
    uint64_t fullVramBytes_ = 0;
    uint64_t proxyVramBytes_ = 0;
    uint64_t frameCounter_ = 1;

    std::unordered_map<QString, Slot> slots_;
    std::unordered_map<ItemId, NoteSlot> noteSlots_;

    mutable QMutex queueMutex_;
    std::deque<DecodedPayload> readyQueue_;
    std::unordered_set<QString> inFlightKeys_;
};

} // namespace pureclone
