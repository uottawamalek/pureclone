#include "TextureCache.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFont>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QRunnable>
#include <QSvgRenderer>
#include <QTextDocument>

#include <algorithm>
#include <cmath>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

namespace pureclone {

namespace {

int nextSvgBucket(float desiredPx, int maxDim) {
    const int clamped = std::clamp(static_cast<int>(std::ceil(desiredPx)), 256, std::min(4096, maxDim));
    int bucket = 256;
    while (bucket < clamped && bucket < 4096) {
        bucket *= 2;
    }
    return std::min(bucket, maxDim);
}

QImage makeProxyImage(const QImage& full) {
    if (full.isNull()) return {};
    constexpr int kProxyMax = 256;
    if (full.width() <= kProxyMax && full.height() <= kProxyMax) {
        return full;
    }
    return full.scaled(kProxyMax, kProxyMax, Qt::KeepAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_RGBA8888);
}

QString noteThemeSignature(const ThemePalette& tp) {
    return QStringLiteral("%1|%2|%3|%4")
        .arg(tp.noteBg.name(QColor::HexArgb),
             tp.noteBorder.name(QColor::HexArgb),
             tp.noteText.name(QColor::HexArgb),
             tp.accent.name(QColor::HexArgb));
}

QImage rasterizeNoteCard(const SceneItem& note, const ThemePalette& tp) {
    constexpr double kDpr = 2.0;
    const QSizeF sz = note.localSize();
    const int pw = std::clamp(static_cast<int>(std::ceil(sz.width() * kDpr)), 64, 4096);
    const int ph = std::clamp(static_cast<int>(std::ceil(sz.height() * kDpr)), 32, 4096);

    QImage img(pw, ph, QImage::Format_RGBA8888);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.scale(kDpr, kDpr);

    const QColor bg = (note.useThemeColors || !note.customBgColor.isValid())
        ? tp.noteBg : note.customBgColor;
    const QColor border = (note.useThemeColors || !note.customBgColor.isValid())
        ? tp.noteBorder : bg.darker(125);
    const QColor fg = (note.useThemeColors || !note.customTextColor.isValid())
        ? tp.noteText : note.customTextColor;

    const QRectF cardRect(1.0, 1.0, sz.width() - 2.0, sz.height() - 2.0);
    QPainterPath path;
    path.addRoundedRect(cardRect, 10.0, 10.0);

    p.fillPath(path, bg);

    // Subtle accent header accent bar at top of note card
    p.save();
    p.setClipPath(path);
    QColor topBar = tp.accent;
    topBar.setAlpha(note.selected ? 190 : 95);
    p.fillRect(QRectF(cardRect.left(), cardRect.top(), cardRect.width(), 4.0), topBar);
    p.restore();

    p.setPen(QPen(border, 1.25));
    p.drawPath(path);

    // Render crisp wrapped text
    QTextDocument doc;
    QFont font;
    font.setPointSizeF(std::clamp(note.fontSize, 8.0, 72.0));
    doc.setDefaultFont(font);
    doc.setDocumentMargin(0.0);
    doc.setTextWidth(std::max(24.0, sz.width() - 28.0));
    doc.setDefaultStyleSheet(QStringLiteral("body { color: %1; }").arg(fg.name()));
    const QString displayText = note.text.isEmpty() ? QStringLiteral("Double-click to edit note...") : note.text;
    doc.setPlainText(displayText);

    p.save();
    p.translate(14.0, 14.0);
    QRectF textClip(0.0, 0.0, sz.width() - 28.0, sz.height() - 24.0);
    p.setClipRect(textClip);
    // Use QAbstractTextDocumentLayout via custom palette so text matches exact theme color
    QTextOption opt = doc.defaultTextOption();
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    doc.setDefaultTextOption(opt);
    p.setPen(note.text.isEmpty() ? tp.textMuted : fg);
    p.setFont(font);
    p.drawText(textClip, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, displayText);
    p.restore();

    return img;
}

} // namespace

TextureCache::TextureCache(MediaStore& mediaStore, QObject* parent)
    : QObject(parent), mediaStore_(mediaStore) {
    // Keep decode pool snappy without starving UI/compositor thread
    const int ideal = std::max(2, std::min(6, QThread::idealThreadCount() - 1));
    decodePool_.setMaxThreadCount(ideal);
}

TextureCache::~TextureCache() {
    decodePool_.waitForDone();
}

void TextureCache::initializeGL(QOpenGLExtraFunctions* gl) {
    if (!gl) return;
    GLint maxDim = 4096;
    gl->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxDim);
    maxTextureSize_ = std::clamp(static_cast<int>(maxDim), 2048, 8192);

    if (auto* ctx = QOpenGLContext::currentContext()) {
        if (ctx->hasExtension(QByteArrayLiteral("GL_EXT_texture_filter_anisotropic"))) {
            hasAnisotropy_ = true;
            GLfloat aniso = 1.0f;
            gl->glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &aniso);
            maxAnisotropy_ = std::clamp(aniso, 1.0f, 8.0f);
        }
    }
}

void TextureCache::releaseAllGL(QOpenGLExtraFunctions* gl) {
    decodePool_.waitForDone();
    if (gl) {
        for (auto& [_, slot] : slots_) {
            if (slot.fullTex) gl->glDeleteTextures(1, &slot.fullTex);
            if (slot.proxyTex) gl->glDeleteTextures(1, &slot.proxyTex);
            for (auto& af : slot.animFrames) {
                if (af.texId) gl->glDeleteTextures(1, &af.texId);
            }
        }
        for (auto& [_, ns] : noteSlots_) {
            if (ns.texId) gl->glDeleteTextures(1, &ns.texId);
        }
    }
    slots_.clear();
    noteSlots_.clear();
    fullVramBytes_ = 0;
    proxyVramBytes_ = 0;
}

void TextureCache::setVramBudgetMB(int mb) {
    vramBudgetBytes_ = static_cast<uint64_t>(std::clamp(mb, 128, 4096)) * 1024ULL * 1024ULL;
}

void TextureCache::beginFrame() {
    ++frameCounter_;
}

TextureCache::DecodedPayload TextureCache::decodeEncodedMedia(const QString& hash,
                                                              const QByteArray& bytes,
                                                              int maxTexDim,
                                                              int svgTargetPx) {
    DecodedPayload out;
    out.hash = hash;
    out.svgTargetPx = svgTargetPx;

    if (bytes.isEmpty()) {
        out.failed = true;
        return out;
    }

    // Vector SVG path
    if (svgTargetPx > 0 || bytes.left(512).contains("<svg")) {
        QSvgRenderer svg(bytes);
        if (svg.isValid()) {
            QSizeF def = svg.defaultSize();
            if (!def.isValid() || def.isEmpty()) def = QSizeF(512, 512);
            const double targetMax = std::clamp(static_cast<double>(svgTargetPx > 0 ? svgTargetPx : 1024),
                                                256.0, static_cast<double>(maxTexDim));
            const double aspect = def.width() / std::max(1.0, def.height());
            int w = 0, h = 0;
            if (aspect >= 1.0) {
                w = static_cast<int>(std::round(targetMax));
                h = std::max(1, static_cast<int>(std::round(targetMax / aspect)));
            } else {
                h = static_cast<int>(std::round(targetMax));
                w = std::max(1, static_cast<int>(std::round(targetMax * aspect)));
            }
            QImage img(w, h, QImage::Format_RGBA8888);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing, true);
            svg.render(&p);
            out.fullRgba = img;
            out.proxyRgba = makeProxyImage(img);
            return out;
        }
    }

    QBuffer buf;
    buf.setData(bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf);
    reader.setAutoTransform(true);

    // Cap decode dimensions at GPU max texture size BEFORE decoding to save massive RAM/CPU
    QSize origSz = reader.size();
    if (origSz.isValid() && (origSz.width() > maxTexDim || origSz.height() > maxTexDim)) {
        reader.setScaledSize(origSz.scaled(maxTexDim, maxTexDim, Qt::KeepAspectRatio));
    }

    const bool animated = reader.supportsAnimation() && reader.imageCount() > 1;
    if (animated) {
        const int count = std::min(reader.imageCount(), 240); // Safety cap for giant GIFs
        out.animFrames.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            QImage frame = reader.read();
            if (frame.isNull()) break;
            if (frame.width() > maxTexDim || frame.height() > maxTexDim) {
                frame = frame.scaled(maxTexDim, maxTexDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            const int delay = std::clamp(reader.nextImageDelay(), 16, 5000);
            out.animFrames.push_back(DecodedFrame{
                frame.convertToFormat(QImage::Format_RGBA8888),
                delay,
            });
            if (!reader.jumpToNextImage()) break;
        }
        if (!out.animFrames.empty()) {
            out.proxyRgba = makeProxyImage(out.animFrames.front().rgba);
            return out;
        }
    }

    QImage img = reader.read();
    if (img.isNull()) {
        out.failed = true;
        return out;
    }
    if (img.width() > maxTexDim || img.height() > maxTexDim) {
        img = img.scaled(maxTexDim, maxTexDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    out.fullRgba = img.convertToFormat(QImage::Format_RGBA8888);
    out.proxyRgba = makeProxyImage(out.fullRgba);
    return out;
}

void TextureCache::scheduleDecode(const QString& hash, const QString& fallbackPath,
                                  int svgTargetPx, int priority) {
    const QString key = svgTargetPx > 0 ? QStringLiteral("%1@%2").arg(hash).arg(svgTargetPx) : hash;
    {
        QMutexLocker lock(&queueMutex_);
        if (inFlightKeys_.contains(key)) return;
        inFlightKeys_.insert(key);
    }

    const int maxDim = maxTextureSize_;
    decodePool_.start([this, hash, fallbackPath, svgTargetPx, maxDim, key]() {
        const QByteArray bytes = mediaStore_.readEncodedBytes(hash, fallbackPath);
        DecodedPayload payload = decodeEncodedMedia(hash, bytes, maxDim, svgTargetPx);
        {
            QMutexLocker lock(&queueMutex_);
            inFlightKeys_.erase(key);
            readyQueue_.push_back(std::move(payload));
        }
        QMetaObject::invokeMethod(this, [this]() { emit textureReady(); }, Qt::QueuedConnection);
    }, priority);
}

GLuint TextureCache::uploadRgbaTexture(QOpenGLExtraFunctions* gl, const QImage& rgba,
                                       bool generateMipmaps, uint64_t* bytesOut) {
    if (!gl || rgba.isNull()) return 0;

    GLuint texId = 0;
    gl->glGenTextures(1, &texId);
    gl->glBindTexture(GL_TEXTURE_2D, texId);
    gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                     rgba.width(), rgba.height(), 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, rgba.constBits());

    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    uint64_t bytes = static_cast<uint64_t>(rgba.width()) * static_cast<uint64_t>(rgba.height()) * 4ULL;
    if (generateMipmaps) {
        gl->glGenerateMipmap(GL_TEXTURE_2D);
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        if (hasAnisotropy_) {
            gl->glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, maxAnisotropy_);
        }
        bytes = (bytes * 4ULL) / 3ULL; // Mipmap pyramid overhead ~33%
    } else {
        gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }

    gl->glBindTexture(GL_TEXTURE_2D, 0);
    if (bytesOut) *bytesOut = bytes;
    return texId;
}

bool TextureCache::processPendingUploads(QOpenGLExtraFunctions* gl, double budgetMs) {
    if (!gl) return false;

    QElapsedTimer timer;
    timer.start();

    while (true) {
        DecodedPayload payload;
        {
            QMutexLocker lock(&queueMutex_);
            if (readyQueue_.empty()) {
                return false;
            }
            payload = std::move(readyQueue_.front());
            readyQueue_.pop_front();
        }

        auto& slot = slots_[payload.hash];
        slot.decodeInFlight = false;
        slot.lastUsedFrame = frameCounter_;

        if (payload.failed) {
            slot.decodeFailed = true;
            continue;
        }
        slot.decodeFailed = false;

        // Upload tiny persistent proxy once
        if (!slot.proxyTex && !payload.proxyRgba.isNull()) {
            uint64_t pBytes = 0;
            slot.proxyTex = uploadRgbaTexture(gl, payload.proxyRgba, true, &pBytes);
            slot.proxySize = payload.proxyRgba.size();
            slot.proxyBytes = pBytes;
            proxyVramBytes_ += pBytes;
        }

        if (!payload.animFrames.empty()) {
            for (auto& oldF : slot.animFrames) {
                if (oldF.texId) {
                    gl->glDeleteTextures(1, &oldF.texId);
                    fullVramBytes_ = (fullVramBytes_ >= oldF.vramBytes) ? (fullVramBytes_ - oldF.vramBytes) : 0;
                }
            }
            slot.animFrames.clear();
            slot.animFrames.reserve(payload.animFrames.size());
            for (const auto& df : payload.animFrames) {
                uint64_t fBytes = 0;
                const GLuint tid = uploadRgbaTexture(gl, df.rgba, true, &fBytes);
                slot.animFrames.push_back(AnimGpuFrame{tid, df.rgba.size(), df.delayMs, fBytes});
                fullVramBytes_ += fBytes;
            }
        } else if (!payload.fullRgba.isNull()) {
            if (slot.fullTex) {
                gl->glDeleteTextures(1, &slot.fullTex);
                fullVramBytes_ = (fullVramBytes_ >= slot.fullBytes) ? (fullVramBytes_ - slot.fullBytes) : 0;
            }
            uint64_t fBytes = 0;
            slot.fullTex = uploadRgbaTexture(gl, payload.fullRgba, true, &fBytes);
            slot.fullSize = payload.fullRgba.size();
            slot.fullBytes = fBytes;
            fullVramBytes_ += fBytes;
            if (payload.svgTargetPx > 0) {
                slot.svgBakedPx = payload.svgTargetPx;
            }
        }

        const double elapsedMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        if (elapsedMs >= budgetMs) {
            QMutexLocker lock(&queueMutex_);
            return !readyQueue_.empty();
        }
    }
}

TextureBinding TextureCache::acquireImage(const SceneItem& item,
                                          float screenPixelSize,
                                          bool visibleInViewport) {
    TextureBinding b;
    if (item.mediaHash.isEmpty()) return b;

    auto& slot = slots_[item.mediaHash];
    if (visibleInViewport) {
        slot.lastUsedFrame = frameCounter_;
    }

    // Animated image path
    if (!slot.animFrames.empty()) {
        const int idx = std::clamp(item.animFrameIndex, 0, static_cast<int>(slot.animFrames.size()) - 1);
        const auto& frame = slot.animFrames[idx];
        b.textureId = frame.texId;
        b.texSize = frame.size;
        b.animFrameCount = static_cast<int>(slot.animFrames.size());
        b.animCurrentDelayMs = frame.delayMs;
        return b;
    }

    // Vector SVG zoom-adaptive crispness
    if (item.isVector) {
        const int wantPx = nextSvgBucket(screenPixelSize * 1.25f, maxTextureSize_);
        if (visibleInViewport && !slot.decodeFailed && wantPx > slot.svgBakedPx && !slot.decodeInFlight) {
            slot.decodeInFlight = true;
            scheduleDecode(item.mediaHash, item.sourcePath, wantPx, 10);
        }
    }

    if (slot.fullTex) {
        b.textureId = slot.fullTex;
        b.texSize = slot.fullSize;
        b.isProxy = false;
        return b;
    }

    // Request async full-res decode if visible or within warm range
    if (!slot.decodeInFlight && !slot.decodeFailed) {
        const bool wantFull = visibleInViewport || (fullVramBytes_ < vramBudgetBytes_ / 2);
        if (wantFull) {
            slot.decodeInFlight = true;
            const int priority = visibleInViewport ? 10 : 0;
            const int svgPx = item.isVector ? nextSvgBucket(screenPixelSize * 1.25f, maxTextureSize_) : 0;
            scheduleDecode(item.mediaHash, item.sourcePath, svgPx, priority);
        }
    }

    if (slot.proxyTex) {
        b.textureId = slot.proxyTex;
        b.texSize = slot.proxySize;
        b.isProxy = true;
        b.isLoading = slot.decodeInFlight;
        return b;
    }

    b.isLoading = true;
    return b;
}

TextureBinding TextureCache::acquireNote(QOpenGLExtraFunctions* gl,
                                         const SceneItem& note,
                                         const ThemePalette& theme) {
    TextureBinding b;
    if (!gl) return b;

    const QString tSig = noteThemeSignature(theme);
    auto& ns = noteSlots_[note.id];
    ns.lastUsedFrame = frameCounter_;

    if (ns.texId != 0 && ns.revision == note.noteRevision && ns.themeSig == tSig) {
        b.textureId = ns.texId;
        b.texSize = ns.size;
        return b;
    }

    if (ns.texId != 0) {
        gl->glDeleteTextures(1, &ns.texId);
        ns.texId = 0;
    }

    const QImage card = rasterizeNoteCard(note, theme);
    ns.texId = uploadRgbaTexture(gl, card, true, nullptr);
    ns.size = card.size();
    ns.revision = note.noteRevision;
    ns.themeSig = tSig;

    b.textureId = ns.texId;
    b.texSize = ns.size;
    return b;
}

void TextureCache::evictIfOverBudget(QOpenGLExtraFunctions* gl) {
    if (!gl || fullVramBytes_ <= vramBudgetBytes_) return;

    struct EvictCandidate {
        QString hash;
        uint64_t lastFrame;
    };
    std::vector<EvictCandidate> candidates;
    candidates.reserve(slots_.size());
    for (const auto& [hash, slot] : slots_) {
        // Never evict items used in the current or immediately preceding frame
        if (slot.lastUsedFrame + 2 >= frameCounter_) continue;
        if (slot.fullTex != 0 || !slot.animFrames.empty()) {
            candidates.push_back({hash, slot.lastUsedFrame});
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.lastFrame < b.lastFrame;
    });

    const uint64_t targetBytes = (vramBudgetBytes_ * 85ULL) / 100ULL;
    for (const auto& c : candidates) {
        if (fullVramBytes_ <= targetBytes) break;
        auto it = slots_.find(c.hash);
        if (it == slots_.end()) continue;
        auto& slot = it->second;
        if (slot.fullTex) {
            gl->glDeleteTextures(1, &slot.fullTex);
            slot.fullTex = 0;
            fullVramBytes_ = (fullVramBytes_ >= slot.fullBytes) ? (fullVramBytes_ - slot.fullBytes) : 0;
            slot.fullBytes = 0;
            slot.svgBakedPx = 0;
        }
        for (auto& af : slot.animFrames) {
            if (af.texId) {
                gl->glDeleteTextures(1, &af.texId);
                fullVramBytes_ = (fullVramBytes_ >= af.vramBytes) ? (fullVramBytes_ - af.vramBytes) : 0;
            }
        }
        slot.animFrames.clear();
    }
}

bool TextureCache::advanceAnimations(std::vector<SceneItem>& items, double deltaMs) {
    bool anyAdvanced = false;
    for (auto& item : items) {
        if (item.type != ItemType::Image || !item.isAnimated || !item.animPlaying || !item.visible) {
            continue;
        }
        auto it = slots_.find(item.mediaHash);
        if (it == slots_.end() || it->second.animFrames.size() <= 1) {
            continue;
        }
        const auto& frames = it->second.animFrames;
        const int idx = std::clamp(item.animFrameIndex, 0, static_cast<int>(frames.size()) - 1);
        item.animElapsedMs += deltaMs * static_cast<double>(item.animSpeed);
        const double delay = static_cast<double>(std::max(16, frames[idx].delayMs));
        if (item.animElapsedMs >= delay) {
            item.animElapsedMs = std::fmod(item.animElapsedMs, delay);
            item.animFrameIndex = (idx + 1) % static_cast<int>(frames.size());
            anyAdvanced = true;
        }
    }
    return anyAdvanced;
}

void TextureCache::invalidateNotes(QOpenGLExtraFunctions* gl) {
    if (gl) {
        for (auto& [_, ns] : noteSlots_) {
            if (ns.texId) gl->glDeleteTextures(1, &ns.texId);
        }
    }
    noteSlots_.clear();
}

CacheStats TextureCache::stats() const {
    CacheStats s;
    s.fullVramBytes = fullVramBytes_;
    s.proxyVramBytes = proxyVramBytes_;
    s.budgetBytes = vramBudgetBytes_;
    for (const auto& [_, slot] : slots_) {
        if (slot.fullTex || !slot.animFrames.empty()) ++s.residentFullCount;
        if (slot.proxyTex) ++s.residentProxyCount;
    }
    QMutexLocker lock(&queueMutex_);
    s.pendingDecodeCount = static_cast<int>(inFlightKeys_.size());
    s.pendingUploadCount = static_cast<int>(readyQueue_.size());
    return s;
}

} // namespace pureclone
