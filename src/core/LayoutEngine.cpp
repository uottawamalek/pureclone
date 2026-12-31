#include "LayoutEngine.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pureclone {

namespace {

struct RectEntry {
    ItemId id = kInvalidItemId;
    Transform2D orig;
    QRectF bounds;
    QString name;
    uint64_t addedOrder = 0;
    double area = 0.0;
};

std::vector<RectEntry> collectEntries(const Scene& scene, const std::vector<ItemId>& ids) {
    std::vector<RectEntry> list;
    list.reserve(ids.size());
    for (ItemId id : ids) {
        const auto* item = scene.findItem(id);
        if (!item || item->locked || item->type == ItemType::Group) {
            continue;
        }
        const QRectF b = item->worldBounds();
        list.push_back(RectEntry{
            item->id,
            item->transform,
            b,
            item->name,
            item->addedOrder,
            b.width() * b.height(),
        });
    }
    return list;
}

QPointF groupAnchorCenter(const std::vector<RectEntry>& list) {
    if (list.empty()) return {};
    QRectF u = list.front().bounds;
    for (size_t i = 1; i < list.size(); ++i) {
        u = u.united(list[i].bounds);
    }
    return u.center();
}

// MaxRects Best-Short-Side-Fit packer for tight PureRef-like Optimal Pack
struct FreeRect {
    double x, y, w, h;
};

struct PackedBox {
    size_t entryIndex;
    double x, y, w, h;
};

bool tryMaxRectsPack(const std::vector<RectEntry>& entries,
                     const std::vector<size_t>& order,
                     double binWidth,
                     double padding,
                     std::vector<PackedBox>& outBoxes,
                     double& outHeight) {
    outBoxes.clear();
    outBoxes.reserve(order.size());
    constexpr double kHugeHeight = 1e9;
    std::vector<FreeRect> freeRects{{0.0, 0.0, binWidth, kHugeHeight}};
    outHeight = 0.0;

    for (size_t idx : order) {
        const double rw = entries[idx].bounds.width() + padding;
        const double rh = entries[idx].bounds.height() + padding;
        if (rw > binWidth + 1e-6) {
            return false;
        }

        double bestShortSide = std::numeric_limits<double>::max();
        double bestLongSide = std::numeric_limits<double>::max();
        double bestY = std::numeric_limits<double>::max();
        int bestIdx = -1;

        for (int i = 0; i < static_cast<int>(freeRects.size()); ++i) {
            const auto& fr = freeRects[i];
            if (fr.w + 1e-6 >= rw && fr.h + 1e-6 >= rh) {
                const double leftoverH = std::abs(fr.w - rw);
                const double leftoverV = std::abs(fr.h - rh);
                const double shortSide = std::min(leftoverH, leftoverV);
                const double longSide = std::max(leftoverH, leftoverV);
                // Prefer top-most tight fit (minimizes height & aspect ratio bloat)
                if (fr.y < bestY - 1e-3 ||
                    (std::abs(fr.y - bestY) <= 1e-3 &&
                     (shortSide < bestShortSide ||
                      (std::abs(shortSide - bestShortSide) <= 1e-3 && longSide < bestLongSide)))) {
                    bestY = fr.y;
                    bestShortSide = shortSide;
                    bestLongSide = longSide;
                    bestIdx = i;
                }
            }
        }

        if (bestIdx < 0) {
            return false;
        }

        const double px = freeRects[bestIdx].x;
        const double py = freeRects[bestIdx].y;
        outBoxes.push_back(PackedBox{idx, px, py, rw, rh});
        outHeight = std::max(outHeight, py + rh);

        // Split intersecting free rects
        std::vector<FreeRect> nextFree;
        nextFree.reserve(freeRects.size() + 4);
        for (const auto& fr : freeRects) {
            const bool overlaps = !(px >= fr.x + fr.w - 1e-6 || px + rw <= fr.x + 1e-6 ||
                                    py >= fr.y + fr.h - 1e-6 || py + rh <= fr.y + 1e-6);
            if (!overlaps) {
                nextFree.push_back(fr);
                continue;
            }
            if (px > fr.x + 1e-6) {
                nextFree.push_back({fr.x, fr.y, px - fr.x, fr.h});
            }
            if (px + rw < fr.x + fr.w - 1e-6) {
                nextFree.push_back({px + rw, fr.y, (fr.x + fr.w) - (px + rw), fr.h});
            }
            if (py > fr.y + 1e-6) {
                nextFree.push_back({fr.x, fr.y, fr.w, py - fr.y});
            }
            if (py + rh < fr.y + fr.h - 1e-6) {
                nextFree.push_back({fr.x, py + rh, fr.w, (fr.y + fr.h) - (py + rh)});
            }
        }

        // Prune contained free rects (keep free list small & fast)
        freeRects.clear();
        for (size_t i = 0; i < nextFree.size(); ++i) {
            bool contained = false;
            const auto& a = nextFree[i];
            for (size_t j = 0; j < nextFree.size(); ++j) {
                if (i == j) continue;
                const auto& b = nextFree[j];
                if (a.x >= b.x - 1e-6 && a.y >= b.y - 1e-6 &&
                    a.x + a.w <= b.x + b.w + 1e-6 && a.y + a.h <= b.y + b.h + 1e-6) {
                    if (j < i || std::abs(a.w - b.w) > 1e-6 || std::abs(a.h - b.h) > 1e-6) {
                        contained = true;
                        break;
                    }
                }
            }
            if (!contained) {
                freeRects.push_back(a);
            }
        }
    }
    return true;
}

} // namespace

std::vector<ItemTransformSnapshot> LayoutEngine::snapshot(const Scene& scene,
                                                          const std::vector<ItemId>& ids) {
    std::vector<ItemTransformSnapshot> out;
    out.reserve(ids.size());
    for (ItemId id : ids) {
        if (const auto* item = scene.findItem(id)) {
            out.push_back({id, item->transform});
        }
    }
    return out;
}

void LayoutEngine::applySnapshot(Scene& scene, const std::vector<ItemTransformSnapshot>& snap) {
    for (const auto& s : snap) {
        if (auto* item = scene.findItem(s.id)) {
            item->transform = s.transform;
        }
    }
    scene.notifyChanged();
}

std::vector<ItemTransformSnapshot> LayoutEngine::arrange(const Scene& scene,
                                                         const std::vector<ItemId>& ids,
                                                         ArrangeMode mode,
                                                         double padding) {
    auto entries = collectEntries(scene, ids);
    if (entries.size() < 2) {
        return snapshot(scene, ids);
    }

    const QPointF anchor = groupAnchorCenter(entries);
    std::vector<ItemTransformSnapshot> result;
    result.reserve(entries.size());

    if (mode == ArrangeMode::Stack) {
        for (const auto& e : entries) {
            Transform2D t = e.orig;
            t.pos = anchor;
            result.push_back({e.id, t});
        }
        return result;
    }

    if (mode == ArrangeMode::OptimalPack) {
        std::vector<size_t> order(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const double maxA = std::max(entries[a].bounds.width(), entries[a].bounds.height());
            const double maxB = std::max(entries[b].bounds.width(), entries[b].bounds.height());
            if (std::abs(maxA - maxB) > 1e-3) return maxA > maxB;
            return entries[a].area > entries[b].area;
        });

        double totalArea = 0.0;
        double maxWidth = 0.0;
        for (const auto& e : entries) {
            totalArea += (e.bounds.width() + padding) * (e.bounds.height() + padding);
            maxWidth = std::max(maxWidth, e.bounds.width() + padding);
        }

        // Sweep candidate target widths around ~1.35:1 landscape ratio for visually balanced boards
        const double idealW = std::max(maxWidth, std::sqrt(totalArea * 1.45));
        double bestScore = std::numeric_limits<double>::max();
        std::vector<PackedBox> bestBoxes;

        for (double mult : {0.85, 1.0, 1.15, 1.35, 1.6}) {
            const double w = std::max(maxWidth, idealW * mult);
            std::vector<PackedBox> boxes;
            double h = 0.0;
            if (tryMaxRectsPack(entries, order, w, padding, boxes, h)) {
                double usedW = 0.0;
                for (const auto& b : boxes) usedW = std::max(usedW, b.x + b.w);
                const double boxArea = usedW * h;
                const double aspectPenalty = 1.0 + 0.15 * std::abs((usedW / std::max(1.0, h)) - 1.45);
                const double score = boxArea * aspectPenalty;
                if (score < bestScore) {
                    bestScore = score;
                    bestBoxes = std::move(boxes);
                }
            }
        }

        double maxX = 0.0, maxY = 0.0;
        for (const auto& b : bestBoxes) {
            maxX = std::max(maxX, b.x + b.w - padding);
            maxY = std::max(maxY, b.y + b.h - padding);
        }
        const QPointF offset = anchor - QPointF(maxX * 0.5, maxY * 0.5);

        for (const auto& b : bestBoxes) {
            const auto& e = entries[b.entryIndex];
            Transform2D t = e.orig;
            const QPointF desiredCenter(b.x + e.bounds.width() * 0.5 + offset.x(),
                                        b.y + e.bounds.height() * 0.5 + offset.y());
            t.pos += (desiredCenter - e.bounds.center());
            result.push_back({e.id, t});
        }
        return result;
    }

    // Ordered row/grid layouts: ByName, ByAddition, BySize, Grid
    if (mode == ArrangeMode::ByName) {
        std::stable_sort(entries.begin(), entries.end(), [](const RectEntry& a, const RectEntry& b) {
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
    } else if (mode == ArrangeMode::ByAddition) {
        std::stable_sort(entries.begin(), entries.end(), [](const RectEntry& a, const RectEntry& b) {
            return a.addedOrder < b.addedOrder;
        });
    } else if (mode == ArrangeMode::BySize) {
        std::stable_sort(entries.begin(), entries.end(), [](const RectEntry& a, const RectEntry& b) {
            return a.area > b.area;
        });
    }

    const int cols = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(entries.size()) * 1.35))));
    std::vector<QPointF> placedTopLeft(entries.size());

    double curX = 0.0;
    double curY = 0.0;
    double rowH = 0.0;
    double totalW = 0.0;

    if (mode == ArrangeMode::Grid) {
        double cellW = 0.0, cellH = 0.0;
        for (const auto& e : entries) {
            cellW = std::max(cellW, e.bounds.width());
            cellH = std::max(cellH, e.bounds.height());
        }
        for (size_t i = 0; i < entries.size(); ++i) {
            const int r = static_cast<int>(i) / cols;
            const int c = static_cast<int>(i) % cols;
            const double cx = c * (cellW + padding) + cellW * 0.5;
            const double cy = r * (cellH + padding) + cellH * 0.5;
            placedTopLeft[i] = {cx - entries[i].bounds.width() * 0.5,
                                cy - entries[i].bounds.height() * 0.5};
            totalW = std::max(totalW, (c + 1) * cellW + c * padding);
            curY = std::max(curY, (r + 1) * cellH + r * padding);
        }
    } else {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i > 0 && static_cast<int>(i) % cols == 0) {
                curX = 0.0;
                curY += rowH + padding;
                rowH = 0.0;
            }
            placedTopLeft[i] = {curX, curY};
            curX += entries[i].bounds.width() + padding;
            totalW = std::max(totalW, curX - padding);
            rowH = std::max(rowH, entries[i].bounds.height());
        }
        curY += rowH;
    }

    const QPointF offset = anchor - QPointF(totalW * 0.5, curY * 0.5);
    for (size_t i = 0; i < entries.size(); ++i) {
        Transform2D t = entries[i].orig;
        const QPointF desiredCenter(placedTopLeft[i].x() + entries[i].bounds.width() * 0.5 + offset.x(),
                                    placedTopLeft[i].y() + entries[i].bounds.height() * 0.5 + offset.y());
        t.pos += (desiredCenter - entries[i].bounds.center());
        result.push_back({entries[i].id, t});
    }
    return result;
}

std::vector<ItemTransformSnapshot> LayoutEngine::align(const Scene& scene,
                                                       const std::vector<ItemId>& ids,
                                                       AlignMode mode) {
    const auto entries = collectEntries(scene, ids);
    if (entries.size() < 2) {
        return snapshot(scene, ids);
    }

    QRectF u = entries.front().bounds;
    for (size_t i = 1; i < entries.size(); ++i) {
        u = u.united(entries[i].bounds);
    }

    std::vector<ItemTransformSnapshot> out;
    out.reserve(entries.size());
    for (const auto& e : entries) {
        Transform2D t = e.orig;
        QPointF delta(0.0, 0.0);
        switch (mode) {
        case AlignMode::Left:    delta.setX(u.left() - e.bounds.left()); break;
        case AlignMode::Right:   delta.setX(u.right() - e.bounds.right()); break;
        case AlignMode::Top:     delta.setY(u.top() - e.bounds.top()); break;
        case AlignMode::Bottom:  delta.setY(u.bottom() - e.bounds.bottom()); break;
        case AlignMode::CenterH: delta.setX(u.center().x() - e.bounds.center().x()); break;
        case AlignMode::CenterV: delta.setY(u.center().y() - e.bounds.center().y()); break;
        }
        t.pos += delta;
        out.push_back({e.id, t});
    }
    return out;
}

std::vector<ItemTransformSnapshot> LayoutEngine::distribute(const Scene& scene,
                                                            const std::vector<ItemId>& ids,
                                                            DistributeMode mode) {
    auto entries = collectEntries(scene, ids);
    if (entries.size() < 3) {
        return snapshot(scene, ids);
    }

    const bool horiz = (mode == DistributeMode::Horizontal);
    std::stable_sort(entries.begin(), entries.end(), [&](const RectEntry& a, const RectEntry& b) {
        return horiz ? (a.bounds.center().x() < b.bounds.center().x())
                     : (a.bounds.center().y() < b.bounds.center().y());
    });

    double totalSpan = horiz
        ? (entries.back().bounds.right() - entries.front().bounds.left())
        : (entries.back().bounds.bottom() - entries.front().bounds.top());
    double sumSizes = 0.0;
    for (const auto& e : entries) {
        sumSizes += horiz ? e.bounds.width() : e.bounds.height();
    }
    const double gap = (totalSpan - sumSizes) / static_cast<double>(entries.size() - 1);

    std::vector<ItemTransformSnapshot> out;
    out.reserve(entries.size());
    double cursor = horiz ? entries.front().bounds.left() : entries.front().bounds.top();
    for (const auto& e : entries) {
        Transform2D t = e.orig;
        if (horiz) {
            const double dx = cursor - e.bounds.left();
            t.pos.rx() += dx;
            cursor += e.bounds.width() + gap;
        } else {
            const double dy = cursor - e.bounds.top();
            t.pos.ry() += dy;
            cursor += e.bounds.height() + gap;
        }
        out.push_back({e.id, t});
    }
    return out;
}

std::vector<ItemTransformSnapshot> LayoutEngine::normalize(const Scene& scene,
                                                           const std::vector<ItemId>& ids,
                                                           NormalizeMode mode) {
    const auto entries = collectEntries(scene, ids);
    if (entries.empty()) {
        return {};
    }

    double sumH = 0.0, sumW = 0.0, sumArea = 0.0;
    for (const auto& e : entries) {
        sumH += e.bounds.height();
        sumW += e.bounds.width();
        sumArea += std::sqrt(std::max(1.0, e.area));
    }
    const double avgH = sumH / static_cast<double>(entries.size());
    const double avgW = sumW / static_cast<double>(entries.size());
    const double avgDiag = sumArea / static_cast<double>(entries.size());

    std::vector<ItemTransformSnapshot> out;
    out.reserve(entries.size());
    for (const auto& e : entries) {
        Transform2D t = e.orig;
        double factor = 1.0;
        switch (mode) {
        case NormalizeMode::Height:
            factor = avgH / std::max(1.0, e.bounds.height());
            t.scaleX *= factor;
            t.scaleY *= factor;
            break;
        case NormalizeMode::Width:
            factor = avgW / std::max(1.0, e.bounds.width());
            t.scaleX *= factor;
            t.scaleY *= factor;
            break;
        case NormalizeMode::Size:
            factor = avgDiag / std::max(1.0, std::sqrt(std::max(1.0, e.area)));
            t.scaleX *= factor;
            t.scaleY *= factor;
            break;
        case NormalizeMode::Scale:
            t.scaleX = 1.0;
            t.scaleY = 1.0;
            break;
        }
        out.push_back({e.id, t});
    }
    return out;
}

} // namespace pureclone
