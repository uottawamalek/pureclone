#include "core/BoardFormat.h"
#include "core/LayoutEngine.h"
#include "core/MediaStore.h"
#include "core/Scene.h"
#include "core/Settings.h"
#include "render/Camera.h"
#include "render/TextureCache.h"
#include "ui/CommandPalette.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <cmath>

using namespace pureclone;

class TestOffscreenRender : public QObject {
    Q_OBJECT
private slots:
    void testCameraZoomInvariantAndFlip() {
        Camera cam;
        const QSizeF vp(1280.0, 800.0);
        const QPointF cursor(340.0, 210.0);

        for (bool flipped : {false, true}) {
            cam.setFlipBoardH(flipped);
            cam.setCenter({150.0, -75.0});
            cam.setZoom(1.3);

            const QPointF worldBefore = cam.screenToWorld(cursor, vp);
            cam.zoomAtScreenPoint(2.25, cursor, vp);
            const QPointF worldAfter = cam.screenToWorld(cursor, vp);

            QVERIFY(std::abs(worldBefore.x() - worldAfter.x()) < 1e-6);
            QVERIFY(std::abs(worldBefore.y() - worldAfter.y()) < 1e-6);

            const QPointF backScreen = cam.worldToScreen(worldAfter, vp);
            QVERIFY(std::abs(backScreen.x() - cursor.x()) < 1e-6);
            QVERIFY(std::abs(backScreen.y() - cursor.y()) < 1e-6);
        }
    }

    void testTextureDecodePngAndSvg() {
        QImage img(512, 256, QImage::Format_RGBA8888);
        img.fill(QColor(122, 162, 247));
        QByteArray pngBytes;
        {
            QBuffer buf(&pngBytes);
            buf.open(QIODevice::WriteOnly);
            img.save(&buf, "PNG");
        }

        const auto dec = TextureCache::decodeEncodedMedia("h1", pngBytes, 4096, 0);
        QVERIFY(!dec.failed);
        QCOMPARE(dec.fullRgba.size(), QSize(512, 256));
        QVERIFY(dec.proxyRgba.width() <= 256 && dec.proxyRgba.height() <= 256);

        // Crisp zoom-adaptive SVG rasterization
        const QByteArray svgBytes =
            "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='50'>"
            "<rect width='100' height='50' fill='#7aa2f7'/></svg>";
        const auto decSvg = TextureCache::decodeEncodedMedia("svg1", svgBytes, 4096, 1024);
        QVERIFY(!decSvg.failed);
        QCOMPARE(decSvg.fullRgba.size(), QSize(1024, 512));
    }

    void testCommandPaletteFuzzyScore() {
        const int exact = CommandPalette::fuzzyScore("pack", "Layout Optimal Pack");
        const int subseq = CommandPalette::fuzzyScore("opk", "Optimal Pack");
        const int miss = CommandPalette::fuzzyScore("zzz", "Optimal Pack");
        QVERIFY(exact > subseq);
        QVERIFY(subseq > 0);
        QVERIFY(miss < 0);
    }

    void testLargeBoard250ItemsSpeed() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        Scene scene;
        MediaStore media;
        std::vector<ItemId> ids;
        ids.reserve(250);

        // Register 10 distinct PNGs shared across 250 board items
        std::vector<MediaInfo> infos;
        for (int k = 0; k < 10; ++k) {
            QImage im(256, 192, QImage::Format_RGBA8888);
            im.fill(QColor::fromHsv(k * 35, 180, 220));
            infos.push_back(media.registerImage(im));
        }

        for (int i = 0; i < 250; ++i) {
            SceneItem it;
            it.type = ItemType::Image;
            it.mediaHash = infos[i % 10].hash;
            it.pixelSize = QSize(200 + (i % 7) * 60, 160 + (i % 5) * 50);
            it.name = QStringLiteral("ref_%1").arg(i);
            ids.push_back(scene.addItem(it).id);
        }

        QElapsedTimer t;
        t.start();
        const auto packed = LayoutEngine::arrange(scene, ids, ArrangeMode::OptimalPack, 12.0);
        LayoutEngine::applySnapshot(scene, packed);
        const qint64 packMs = t.elapsed();

        const QString boardFile = tmp.filePath("big250.pclone");
        t.restart();
        QVERIFY(BoardFormat::save(boardFile, scene, media, CameraState{}));
        const qint64 saveMs = t.elapsed();

        Scene scene2;
        MediaStore media2;
        t.restart();
        const auto res = BoardFormat::load(boardFile, scene2, media2);
        const qint64 loadMs = t.elapsed();

        QVERIFY(res.ok);
        QCOMPARE(res.loadedItems, 250);
        qInfo() << "250-item perf: pack=" << packMs << "ms, save=" << saveMs << "ms, mmap-load=" << loadMs << "ms";
        QVERIFY2(loadMs < 150, "mmap board load should be nearly instantaneous (<150ms)");
    }
};

QTEST_MAIN(TestOffscreenRender)
#include "test_offscreen_render.moc"
