#include "Scene.h"

#include <algorithm>
#include <limits>
#include <unordered_set>

namespace pureclone {

Scene::Scene(QObject* parent) : QObject(parent) {}

ItemId Scene::allocateId() {
    return nextId_++;
}

void Scene::syncNextId(ItemId minNextId) {
    if (minNextId >= nextId_) {
        nextId_ = minNextId + 1;
    }
}

void Scene::rebuildIndex() {
    idToIndex_.clear();
    idToIndex_.reserve(items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
        idToIndex_[items_[i].id] = i;
    }
}

int64_t Scene::nextTopZ() {
    int64_t maxZ = 0;
    for (const auto& it : items_) {
        if (it.zIndex > maxZ) {
            maxZ = it.zIndex;
        }
    }
    return maxZ + 1;
}

SceneItem& Scene::addItem(SceneItem item) {
    if (item.id == kInvalidItemId) {
        item.id = allocateId();
    } else {
        syncNextId(item.id);
    }
    if (item.addedOrder == 0) {
        item.addedOrder = nextAddedOrder_++;
    } else if (item.addedOrder >= nextAddedOrder_) {
        nextAddedOrder_ = item.addedOrder + 1;
    }
    if (item.zIndex == 0 && !items_.empty()) {
        item.zIndex = (item.type == ItemType::Group) ? -1 : nextTopZ();
    }
    idToIndex_[item.id] = items_.size();
    items_.push_back(std::move(item));
    emit sceneChanged();
    return items_.back();
}

bool Scene::removeItem(ItemId id) {
    auto it = idToIndex_.find(id);
    if (it == idToIndex_.end()) {
        return false;
    }
    const size_t idx = it->second;
    const bool wasGroup = (items_[idx].type == ItemType::Group);
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(idx));
    if (wasGroup) {
        for (auto& child : items_) {
            if (child.parentId == id) {
                child.parentId = kInvalidItemId;
            }
        }
    }
    rebuildIndex();
    emit sceneChanged();
    emit selectionChanged();
    return true;
}

std::vector<SceneItem> Scene::removeItems(const std::vector<ItemId>& ids) {
    std::unordered_set<ItemId> toRemove(ids.begin(), ids.end());
    std::vector<SceneItem> removed;
    std::vector<SceneItem> kept;
    kept.reserve(items_.size());

    for (auto& item : items_) {
        if (toRemove.contains(item.id)) {
            removed.push_back(std::move(item));
        } else {
            if (toRemove.contains(item.parentId)) {
                item.parentId = kInvalidItemId;
            }
            kept.push_back(std::move(item));
        }
    }
    items_ = std::move(kept);
    rebuildIndex();
    if (!removed.empty()) {
        emit sceneChanged();
        emit selectionChanged();
    }
    return removed;
}

void Scene::restoreItems(const std::vector<SceneItem>& items) {
    for (const auto& item : items) {
        if (idToIndex_.contains(item.id)) {
            items_[idToIndex_[item.id]] = item;
        } else {
            syncNextId(item.id);
            idToIndex_[item.id] = items_.size();
            items_.push_back(item);
        }
    }
    rebuildIndex();
    emit sceneChanged();
    emit selectionChanged();
}

void Scene::clear() {
    items_.clear();
    idToIndex_.clear();
    nextId_ = 1;
    nextAddedOrder_ = 1;
    emit sceneChanged();
    emit selectionChanged();
}

SceneItem* Scene::findItem(ItemId id) {
    auto it = idToIndex_.find(id);
    if (it == idToIndex_.end()) {
        return nullptr;
    }
    return &items_[it->second];
}

const SceneItem* Scene::findItem(ItemId id) const {
    auto it = idToIndex_.find(id);
    if (it == idToIndex_.end()) {
        return nullptr;
    }
    return &items_[it->second];
}

std::vector<const SceneItem*> Scene::sortedForRender() const {
    std::vector<const SceneItem*> out;
    out.reserve(items_.size());
    for (const auto& item : items_) {
        if (!item.visible) {
            continue;
        }
        // Hide children of collapsed groups
        if (item.parentId != kInvalidItemId) {
            if (const auto* parent = findItem(item.parentId)) {
                if (parent->collapsed || !parent->visible) {
                    continue;
                }
            }
        }
        out.push_back(&item);
    }
    std::stable_sort(out.begin(), out.end(), [](const SceneItem* a, const SceneItem* b) {
        // Groups always sit behind non-groups unless explicitly layered above
        const int aLayer = (a->type == ItemType::Group) ? 0 : (a->type == ItemType::Stroke ? 2 : 1);
        const int bLayer = (b->type == ItemType::Group) ? 0 : (b->type == ItemType::Stroke ? 2 : 1);
        if (aLayer != bLayer) {
            return aLayer < bLayer;
        }
        if (a->zIndex != b->zIndex) {
            return a->zIndex < b->zIndex;
        }
        return a->addedOrder < b->addedOrder;
    });
    return out;
}

ItemId Scene::hitTest(const QPointF& worldPt, double toleranceWorld,
                      bool includeLocked, bool includeGroups) const {
    auto ordered = sortedForRender();
    for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) {
        const SceneItem* item = *it;
        if (!includeLocked && item->locked) {
            continue;
        }
        if (!includeGroups && item->type == ItemType::Group) {
            continue;
        }
        // Fast AABB reject
        QRectF bounds = item->worldBounds();
        if (toleranceWorld > 0.0) {
            bounds.adjust(-toleranceWorld, -toleranceWorld, toleranceWorld, toleranceWorld);
        }
        if (!bounds.contains(worldPt)) {
            continue;
        }
        if (item->hitTest(worldPt, toleranceWorld)) {
            return item->id;
        }
    }
    return kInvalidItemId;
}

std::vector<ItemId> Scene::queryRect(const QRectF& worldRect, bool includeLocked) const {
    std::vector<ItemId> result;
    const QRectF norm = worldRect.normalized();
    for (const auto& item : items_) {
        if (!item.visible) {
            continue;
        }
        if (!includeLocked && item.locked) {
            continue;
        }
        if (item.parentId != kInvalidItemId) {
            if (const auto* parent = findItem(item.parentId)) {
                if (parent->collapsed) {
                    continue;
                }
            }
        }
        if (norm.intersects(item.worldBounds())) {
            result.push_back(item.id);
        }
    }
    return result;
}

void Scene::clearSelection() {
    bool changed = false;
    for (auto& item : items_) {
        if (item.selected) {
            item.selected = false;
            changed = true;
        }
    }
    if (changed) {
        emit selectionChanged();
    }
}

void Scene::selectItem(ItemId id, bool additive, bool toggle) {
    bool changed = false;
    if (!additive) {
        for (auto& item : items_) {
            const bool want = (item.id == id);
            if (item.selected != want) {
                item.selected = want;
                changed = true;
            }
        }
    } else if (auto* item = findItem(id)) {
        const bool want = toggle ? !item->selected : true;
        if (item->selected != want) {
            item->selected = want;
            changed = true;
        }
    }
    if (changed) {
        emit selectionChanged();
    }
}

void Scene::selectItems(const std::vector<ItemId>& ids, bool additive) {
    std::unordered_set<ItemId> set(ids.begin(), ids.end());
    bool changed = false;
    for (auto& item : items_) {
        const bool want = set.contains(item.id) || (additive && item.selected);
        if (item.selected != want) {
            item.selected = want;
            changed = true;
        }
    }
    if (changed) {
        emit selectionChanged();
    }
}

void Scene::selectAll() {
    bool changed = false;
    for (auto& item : items_) {
        if (item.visible && !item.locked && !item.selected) {
            item.selected = true;
            changed = true;
        }
    }
    if (changed) {
        emit selectionChanged();
    }
}

void Scene::invertSelection() {
    bool changed = false;
    for (auto& item : items_) {
        if (item.visible && !item.locked) {
            item.selected = !item.selected;
            changed = true;
        }
    }
    if (changed) {
        emit selectionChanged();
    }
}

std::vector<ItemId> Scene::selectedIds() const {
    std::vector<ItemId> out;
    for (const auto& item : items_) {
        if (item.selected) {
            out.push_back(item.id);
        }
    }
    return out;
}

std::vector<SceneItem*> Scene::selectedItems() {
    std::vector<SceneItem*> out;
    for (auto& item : items_) {
        if (item.selected) {
            out.push_back(&item);
        }
    }
    return out;
}

std::vector<const SceneItem*> Scene::selectedItems() const {
    std::vector<const SceneItem*> out;
    for (const auto& item : items_) {
        if (item.selected) {
            out.push_back(&item);
        }
    }
    return out;
}

size_t Scene::selectedCount() const {
    size_t n = 0;
    for (const auto& item : items_) {
        if (item.selected) ++n;
    }
    return n;
}

QRectF Scene::sceneBounds() const {
    QRectF bounds;
    bool first = true;
    for (const auto& item : items_) {
        if (!item.visible) continue;
        const QRectF b = item.worldBounds();
        bounds = first ? b : bounds.united(b);
        first = false;
    }
    return bounds;
}

QRectF Scene::selectionBounds() const {
    QRectF bounds;
    bool first = true;
    for (const auto& item : items_) {
        if (!item.selected || !item.visible) continue;
        const QRectF b = item.worldBounds();
        bounds = first ? b : bounds.united(b);
        first = false;
    }
    return bounds;
}

void Scene::bringToFront(const std::vector<ItemId>& ids) {
    if (ids.empty()) return;
    int64_t z = nextTopZ();
    for (ItemId id : ids) {
        if (auto* item = findItem(id)) {
            item->zIndex = z++;
        }
    }
    emit sceneChanged();
}

void Scene::sendToBack(const std::vector<ItemId>& ids) {
    if (ids.empty()) return;
    int64_t minZ = std::numeric_limits<int64_t>::max();
    for (const auto& item : items_) {
        minZ = std::min(minZ, item.zIndex);
    }
    if (minZ == std::numeric_limits<int64_t>::max()) minZ = 0;
    int64_t z = minZ - static_cast<int64_t>(ids.size());
    for (ItemId id : ids) {
        if (auto* item = findItem(id)) {
            item->zIndex = z++;
        }
    }
    emit sceneChanged();
}

void Scene::stepForward(const std::vector<ItemId>& ids) {
    for (ItemId id : ids) {
        if (auto* item = findItem(id)) {
            item->zIndex += 1;
        }
    }
    emit sceneChanged();
}

void Scene::stepBackward(const std::vector<ItemId>& ids) {
    for (ItemId id : ids) {
        if (auto* item = findItem(id)) {
            item->zIndex -= 1;
        }
    }
    emit sceneChanged();
}

ItemId Scene::groupSelection(const QString& groupName) {
    const auto sel = selectedIds();
    if (sel.empty()) {
        return kInvalidItemId;
    }
    QRectF bounds;
    bool first = true;
    for (ItemId id : sel) {
        const auto* item = findItem(id);
        if (!item || item->type == ItemType::Group) continue;
        bounds = first ? item->worldBounds() : bounds.united(item->worldBounds());
        first = false;
    }
    if (first) {
        return kInvalidItemId;
    }

    constexpr double pad = 28.0;
    constexpr double header = 32.0;
    bounds.adjust(-pad, -(pad + header), pad, pad);

    SceneItem group;
    group.id = allocateId();
    group.type = ItemType::Group;
    group.name = groupName;
    group.transform.pos = bounds.center();
    group.groupSize = bounds.size();
    group.zIndex = -1;
    const ItemId gid = group.id;
    addItem(std::move(group));

    for (ItemId id : sel) {
        if (auto* item = findItem(id)) {
            if (item->type != ItemType::Group) {
                item->parentId = gid;
                item->selected = false;
            }
        }
    }
    if (auto* g = findItem(gid)) {
        g->selected = true;
    }
    emit sceneChanged();
    emit selectionChanged();
    return gid;
}

void Scene::ungroupSelection() {
    std::vector<ItemId> groupsToDelete;
    for (const auto& item : items_) {
        if (item.selected && item.type == ItemType::Group) {
            groupsToDelete.push_back(item.id);
        }
    }
    if (!groupsToDelete.empty()) {
        for (ItemId gid : groupsToDelete) {
            for (auto& item : items_) {
                if (item.parentId == gid) {
                    item.parentId = kInvalidItemId;
                    item.selected = true;
                }
            }
        }
        removeItems(groupsToDelete);
        return;
    }

    // Or detach selected children from their parent group
    bool changed = false;
    for (auto& item : items_) {
        if (item.selected && item.parentId != kInvalidItemId) {
            item.parentId = kInvalidItemId;
            changed = true;
        }
    }
    if (changed) {
        emit sceneChanged();
    }
}

std::vector<ItemId> Scene::childrenOf(ItemId groupId) const {
    std::vector<ItemId> out;
    for (const auto& item : items_) {
        if (item.parentId == groupId) {
            out.push_back(item.id);
        }
    }
    return out;
}

void Scene::fitGroupBoundsToChildren(ItemId groupId, double padding) {
    auto* group = findItem(groupId);
    if (!group || group->type != ItemType::Group) {
        return;
    }
    QRectF bounds;
    bool first = true;
    for (const auto& item : items_) {
        if (item.parentId == groupId && item.visible) {
            bounds = first ? item.worldBounds() : bounds.united(item.worldBounds());
            first = false;
        }
    }
    if (first) return;
    bounds.adjust(-padding, -(padding + 28.0), padding, padding);
    group->transform.pos = bounds.center();
    group->transform.scaleX = 1.0;
    group->transform.scaleY = 1.0;
    group->transform.rotationDeg = 0.0;
    group->groupSize = bounds.size();
}

void Scene::moveItemWithChildren(ItemId id, const QPointF& delta) {
    auto* item = findItem(id);
    if (!item || item->locked) return;
    item->transform.pos += delta;
    if (item->type == ItemType::Group) {
        for (auto& child : items_) {
            if (child.parentId == id && !child.locked) {
                child.transform.pos += delta;
            }
        }
    }
}

void Scene::setBgMode(CanvasBgMode m) {
    if (bgMode_ != m) {
        bgMode_ = m;
        emit visualSettingsChanged();
    }
}

void Scene::setCustomBgColor(const QColor& c) {
    if (customBgColor_ != c) {
        customBgColor_ = c;
        emit visualSettingsChanged();
    }
}

void Scene::setBgOpacity(float a) {
    const float clamped = std::clamp(a, 0.05f, 1.0f);
    if (std::abs(bgOpacity_ - clamped) > 1e-4f) {
        bgOpacity_ = clamped;
        emit visualSettingsChanged();
    }
}

void Scene::setGridMode(GridMode m) {
    if (gridMode_ != m) {
        gridMode_ = m;
        emit visualSettingsChanged();
    }
}

void Scene::setCanvasLocked(bool l) {
    if (canvasLocked_ != l) {
        canvasLocked_ = l;
        emit visualSettingsChanged();
    }
}

void Scene::notifyChanged() {
    emit sceneChanged();
}

void Scene::notifySelectionChanged() {
    emit selectionChanged();
}

} // namespace pureclone
