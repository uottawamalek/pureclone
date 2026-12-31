#include "core/LayoutEngine.h"
#include "core/Scene.h"
#include "core/UndoStack.h"

#include <QtTest/QtTest>
#include <cmath>

using namespace pureclone;

class TestSceneLayout : public QObject {
    Q_OBJECT
private slots:
    void testTransformAndHitTest() {
        SceneItem item;
        item.id = 1;
        item.type = ItemType::Image;
        item.pixelSize = QSize(200, 100);
        item.transform.pos = {100.0, 50.0};
        item.transform.scaleX = 2.0;
        item.transform.scaleY = 1.0;
        item.transform.rotationDeg = 90.0;

        // After 90 deg rotation, width(400) runs vertically, height(100) horizontally
        QVERIFY(item.hitTest({100.0, 50.0}));
        QVERIFY(item.hitTest({100.0, 240.0}));   // within +/- 200 vertical
        QVERIFY(!item.hitTest({220.0, 50.0}));   // outside +/- 50 horizontal

        // Non-destructive crop shrinks local size
        item.crop = {0.25, 0.0, 0.75, 1.0};
        QCOMPARE(item.localSize(), QSizeF(100.0, 100.0));
    }

    void testGroupsAndZOrder() {
        Scene scene;
        SceneItem a; a.type = ItemType::Image; a.pixelSize = {100, 100}; a.transform.pos = {0, 0};
        SceneItem b; b.type = ItemType::Image; b.pixelSize = {100, 100}; b.transform.pos = {200, 0};
        const ItemId idA = scene.addItem(a).id;
        const ItemId idB = scene.addItem(b).id;

        scene.selectItems({idA, idB});
        const ItemId gid = scene.groupSelection(QStringLiteral("Chars"));
        QVERIFY(gid != kInvalidItemId);
        QCOMPARE(scene.childrenOf(gid).size(), size_t(2));

        // Moving group moves its children
        scene.moveItemWithChildren(gid, {50.0, -30.0});
        QCOMPARE(scene.findItem(idA)->transform.pos, QPointF(50.0, -30.0));
        QCOMPARE(scene.findItem(idB)->transform.pos, QPointF(250.0, -30.0));

        // Collapsing hides children from render order
        scene.findItem(gid)->collapsed = true;
        QCOMPARE(scene.sortedForRender().size(), size_t(1));
        scene.findItem(gid)->collapsed = false;
        QCOMPARE(scene.sortedForRender().size(), size_t(3));

        // Ungroup restores children
        scene.selectItem(gid);
        scene.ungroupSelection();
        QVERIFY(scene.findItem(gid) == nullptr);
        QCOMPARE(scene.findItem(idA)->parentId, kInvalidItemId);
    }

    void testOptimalPackNonOverlapping() {
        Scene scene;
        std::vector<ItemId> ids;
        const std::vector<QSize> sizes{
            {300, 200}, {150, 400}, {500, 250}, {120, 120}, {240, 180},
            {420, 310}, {180, 90},  {260, 260}, {340, 140}, {200, 320},
        };
        for (size_t i = 0; i < sizes.size(); ++i) {
            SceneItem it;
            it.type = ItemType::Image;
            it.pixelSize = sizes[i];
            it.name = QStringLiteral("img_%1").arg(i);
            it.transform.pos = {0, 0}; // All stacked initially!
            ids.push_back(scene.addItem(it).id);
        }

        const auto packed = LayoutEngine::arrange(scene, ids, ArrangeMode::OptimalPack, 12.0);
        LayoutEngine::applySnapshot(scene, packed);

        // Verify zero overlap between any pair of packed items
        for (size_t i = 0; i < ids.size(); ++i) {
            const QRectF ri = scene.findItem(ids[i])->worldBounds();
            for (size_t j = i + 1; j < ids.size(); ++j) {
                const QRectF rj = scene.findItem(ids[j])->worldBounds();
                const QRectF inter = ri.intersected(rj);
                QVERIFY2(inter.isEmpty() || inter.width() < 0.5 || inter.height() < 0.5,
                         "OptimalPack produced overlapping items!");
            }
        }
    }

    void testAlignDistributeNormalizeUndo() {
        Scene scene;
        UndoStack undo;
        std::vector<ItemId> ids;
        for (int i = 0; i < 3; ++i) {
            SceneItem it;
            it.type = ItemType::Image;
            it.pixelSize = QSize(100 * (i + 1), 100 * (i + 1));
            it.transform.pos = {double(i * 400), double(i * 75)};
            ids.push_back(scene.addItem(it).id);
        }

        // Normalize height + undo
        const auto beforeNorm = LayoutEngine::snapshot(scene, ids);
        const auto afterNorm = LayoutEngine::normalize(scene, ids, NormalizeMode::Height);
        undo.push(std::make_unique<LambdaCommand>(
            QStringLiteral("NormH"),
            [&]() { LayoutEngine::applySnapshot(scene, afterNorm); },
            [&]() { LayoutEngine::applySnapshot(scene, beforeNorm); }));

        const double h0 = scene.findItem(ids[0])->worldBounds().height();
        const double h1 = scene.findItem(ids[1])->worldBounds().height();
        const double h2 = scene.findItem(ids[2])->worldBounds().height();
        QVERIFY(std::abs(h0 - h1) < 1e-3);
        QVERIFY(std::abs(h1 - h2) < 1e-3);

        undo.undo();
        QVERIFY(std::abs(scene.findItem(ids[0])->worldBounds().height() - 100.0) < 1e-3);
        QVERIFY(std::abs(scene.findItem(ids[2])->worldBounds().height() - 300.0) < 1e-3);

        // Align Left
        const auto aligned = LayoutEngine::align(scene, ids, AlignMode::Left);
        LayoutEngine::applySnapshot(scene, aligned);
        QVERIFY(std::abs(scene.findItem(ids[0])->worldBounds().left() -
                         scene.findItem(ids[2])->worldBounds().left()) < 1e-3);
    }
};

QTEST_MAIN(TestSceneLayout)
#include "test_scene_layout.moc"
