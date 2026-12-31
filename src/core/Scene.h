#pragma once

#include "SceneItem.h"
#include "Types.h"

#include <QObject>
#include <QRectF>

#include <unordered_map>
#include <vector>

namespace pureclone {

class Scene : public QObject {
    Q_OBJECT
public:
    explicit Scene(QObject* parent = nullptr);

    // Item lifecycle
    ItemId allocateId();
    SceneItem& addItem(SceneItem item);
    bool removeItem(ItemId id);
    std::vector<SceneItem> removeItems(const std::vector<ItemId>& ids);
    void restoreItems(const std::vector<SceneItem>& items);
    void clear();

    // Accessors
    [[nodiscard]] SceneItem* findItem(ItemId id);
    [[nodiscard]] const SceneItem* findItem(ItemId id) const;
    [[nodiscard]] const std::vector<SceneItem>& items() const { return items_; }
    [[nodiscard]] std::vector<SceneItem>& itemsMutable() { return items_; }
    [[nodiscard]] size_t itemCount() const { return items_.size(); }
    [[nodiscard]] bool isEmpty() const { return items_.empty(); }

    // Sorted order for rendering (ascending zIndex; Groups behind their children)
    [[nodiscard]] std::vector<const SceneItem*> sortedForRender() const;

    // Spatial queries & hit-testing (top-most first)
    [[nodiscard]] ItemId hitTest(const QPointF& worldPt, double toleranceWorld = 0.0,
                                 bool includeLocked = true, bool includeGroups = true) const;
    [[nodiscard]] std::vector<ItemId> queryRect(const QRectF& worldRect,
                                                bool includeLocked = false) const;

    // Selection management
    void clearSelection();
    void selectItem(ItemId id, bool additive = false, bool toggle = false);
    void selectItems(const std::vector<ItemId>& ids, bool additive = false);
    void selectAll();
    void invertSelection();
    [[nodiscard]] std::vector<ItemId> selectedIds() const;
    [[nodiscard]] std::vector<SceneItem*> selectedItems();
    [[nodiscard]] std::vector<const SceneItem*> selectedItems() const;
    [[nodiscard]] size_t selectedCount() const;

    // Bounding boxes
    [[nodiscard]] QRectF sceneBounds() const;
    [[nodiscard]] QRectF selectionBounds() const;

    // Z-order operations
    void bringToFront(const std::vector<ItemId>& ids);
    void sendToBack(const std::vector<ItemId>& ids);
    void stepForward(const std::vector<ItemId>& ids);
    void stepBackward(const std::vector<ItemId>& ids);
    int64_t nextTopZ();

    // Groups & hierarchy
    ItemId groupSelection(const QString& groupName = QStringLiteral("Group"));
    void ungroupSelection();
    [[nodiscard]] std::vector<ItemId> childrenOf(ItemId groupId) const;
    void fitGroupBoundsToChildren(ItemId groupId, double padding = 24.0);
    void moveItemWithChildren(ItemId id, const QPointF& delta);

    // Global board properties (persisted in .pclone)
    CanvasBgMode bgMode() const { return bgMode_; }
    void setBgMode(CanvasBgMode m);
    QColor customBgColor() const { return customBgColor_; }
    void setCustomBgColor(const QColor& c);
    float bgOpacity() const { return bgOpacity_; }
    void setBgOpacity(float a);
    GridMode gridMode() const { return gridMode_; }
    void setGridMode(GridMode m);
    bool canvasLocked() const { return canvasLocked_; }
    void setCanvasLocked(bool l);

    // Notification helpers
    void notifyChanged();
    void notifySelectionChanged();

    // ID counter access for deserialization
    void syncNextId(ItemId minNextId);

signals:
    void sceneChanged();
    void selectionChanged();
    void visualSettingsChanged();

private:
    void rebuildIndex();

    std::vector<SceneItem> items_;
    std::unordered_map<ItemId, size_t> idToIndex_;
    ItemId nextId_ = 1;
    uint64_t nextAddedOrder_ = 1;

    CanvasBgMode bgMode_ = CanvasBgMode::FollowTheme;
    QColor customBgColor_{30, 30, 36};
    float bgOpacity_ = 1.0f;
    GridMode gridMode_ = GridMode::Dots;
    bool canvasLocked_ = false;
};

} // namespace pureclone
