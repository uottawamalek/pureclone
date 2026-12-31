#include "core/BoardFormat.h"
#include "core/MediaStore.h"
#include "core/PurImporter.h"
#include "core/Scene.h"

#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <zlib.h>

using namespace pureclone;

namespace {
QByteArray makeTestPng(int w, int h, const QColor& col) {
    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(col);
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return out;
}
} // namespace

class TestFormats : public QObject {
    Q_OBJECT
private slots:
    void testPcloneMmapRoundTripAndDedup() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        const QString linkedImgPath = tmp.filePath("linked.png");
        const QByteArray pngA = makeTestPng(120, 80, QColor(220, 80, 90));
        const QByteArray pngB = makeTestPng(64, 64, QColor(80, 190, 240));
        {
            QFile f(linkedImgPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(pngB);
        }

        Scene scene;
        MediaStore media;

        const MediaInfo miA = media.registerBytes(pngA, "a.png");
        const MediaInfo miLinked = media.registerFile(linkedImgPath, true);
        QCOMPARE(miA.pixelSize, QSize(120, 80));
        QCOMPARE(miLinked.pixelSize, QSize(64, 64));

        // Two items referencing the SAME embedded image hash (tests deduplication!)
        SceneItem img1;
        img1.type = ItemType::Image;
        img1.mediaHash = miA.hash;
        img1.pixelSize = miA.pixelSize;
        img1.transform = {{42.5, -18.25}, 1.5, 1.5, 30.0};
        img1.crop = {0.1, 0.2, 0.9, 0.85};
        img1.flipH = true;
        img1.grayscale = true;
        img1.opacity = 0.75f;
        img1.name = QStringLiteral("HeroRef");
        scene.addItem(img1);

        SceneItem img1Dup = img1;
        img1Dup.id = kInvalidItemId;
        img1Dup.transform.pos = {300.0, 100.0};
        scene.addItem(img1Dup);

        // Linked image item
        SceneItem imgLinked;
        imgLinked.type = ItemType::Image;
        imgLinked.mediaHash = miLinked.hash;
        imgLinked.sourcePath = linkedImgPath;
        imgLinked.linked = true;
        imgLinked.pixelSize = miLinked.pixelSize;
        scene.addItem(imgLinked);

        // Note item
        SceneItem note;
        note.type = ItemType::Note;
        note.text = QStringLiteral("Check rim lighting on shoulder!");
        note.noteSize = {280.0, 140.0};
        note.transform.pos = {-120.0, 90.0};
        scene.addItem(note);

        // Markup stroke item
        SceneItem stroke;
        stroke.type = ItemType::Stroke;
        stroke.strokeKind = MarkupTool::Arrow;
        stroke.strokeWidth = 5.0f;
        stroke.setStrokeFromWorldPoints({{{0, 0}, 1.0f}, {{100, 50}, 1.0f}});
        scene.addItem(stroke);

        scene.setBgMode(CanvasBgMode::NeutralGray);
        scene.setBgOpacity(0.85f);
        scene.setGridMode(GridMode::Lines);

        CameraState cam{{12.0, -34.0}, 1.75, true, true};
        const QString boardPath = tmp.filePath("test_board.pclone");
        QString err;
        QVERIFY2(BoardFormat::save(boardPath, scene, media, cam, &err), qPrintable(err));
        QVERIFY(BoardFormat::isPcloneFile(boardPath));

        // Load into brand-new Scene & MediaStore (via mmap zero-copy!)
        Scene loadedScene;
        MediaStore loadedMedia;
        const auto res = BoardFormat::load(boardPath, loadedScene, loadedMedia);
        QVERIFY2(res.ok, qPrintable(res.error));
        QCOMPARE(res.loadedItems, 5);
        QCOMPARE(res.missingLinkedFiles, 0);
        QCOMPARE(res.camera.center, QPointF(12.0, -34.0));
        QVERIFY(std::abs(res.camera.zoom - 1.75) < 1e-6);
        QCOMPARE(res.camera.flipBoardH, true);
        QCOMPARE(res.camera.globalGrayscale, true);
        QCOMPARE(loadedScene.bgMode(), CanvasBgMode::NeutralGray);
        QCOMPARE(loadedScene.gridMode(), GridMode::Lines);

        // Verify mmap-backed blob reads exact original PNG bytes
        QCOMPARE(loadedMedia.readEncodedBytes(miA.hash), pngA);
        QCOMPARE(loadedMedia.readEncodedBytes(miLinked.hash), pngB);

        // Verify item properties preserved
        bool foundNote = false;
        bool foundHero = false;
        for (const auto& it : loadedScene.items()) {
            if (it.type == ItemType::Note) {
                QCOMPARE(it.text, QStringLiteral("Check rim lighting on shoulder!"));
                foundNote = true;
            }
            if (it.name == QStringLiteral("HeroRef") && it.transform.pos.x() < 100.0) {
                QVERIFY(it.flipH);
                QVERIFY(it.grayscale);
                QVERIFY(std::abs(it.crop.left - 0.1) < 1e-6);
                QVERIFY(std::abs(it.opacity - 0.75f) < 1e-4f);
                foundHero = true;
            }
        }
        QVERIFY(foundNote);
        QVERIFY(foundHero);
    }

    void testPurImporterZlibAndRawRecovery() {
        // Synthesize a realistic PureRef-like binary payload containing:
        // - Raw header garbage
        // - Embedded raw PNG
        // - Zlib-compressed stream containing a second PNG + JSON metadata/note
        const QByteArray png1 = makeTestPng(96, 64, QColor(255, 120, 40));
        const QByteArray png2 = makeTestPng(80, 110, QColor(40, 210, 140));

        QByteArray innerStream;
        innerStream.append("PUR_CHUNK_DATA_V2");
        innerStream.append(png2);
        QJsonObject meta;
        QJsonArray items;
        QJsonObject m0; m0["x"] = 10; m0["y"] = 20; m0["scale"] = 1.25;
        QJsonObject m1; m1["x"] = 250; m1["y"] = 40; m1["scale"] = 0.8;
        QJsonObject n0; n0["x"] = 50; n0["y"] = -80; n0["text"] = "Lighting study";
        items.append(m0); items.append(m1); items.append(n0);
        meta["items"] = items;
        innerStream.append(QJsonDocument(meta).toJson(QJsonDocument::Compact));

        uLongf compLen = compressBound(static_cast<uLong>(innerStream.size()));
        QByteArray compressed(static_cast<qsizetype>(compLen), Qt::Uninitialized);
        QCOMPARE(compress2(reinterpret_cast<Bytef*>(compressed.data()), &compLen,
                           reinterpret_cast<const Bytef*>(innerStream.constData()),
                           static_cast<uLong>(innerStream.size()), 6), Z_OK);
        compressed.resize(static_cast<qsizetype>(compLen));

        QByteArray fakePur;
        fakePur.append(QByteArray("\x00\x01\x02\x03PUREREF_SYNTH_HEADER", 24));
        fakePur.append(png1);
        fakePur.append(QByteArray("\x00\x00\x12\x34", 4));
        fakePur.append(compressed);

        Scene scene;
        MediaStore media;
        const auto res = PurImporter::importBytes(fakePur, "sample", scene, media);
        QVERIFY2(res.ok, qPrintable(res.error));
        QCOMPARE(res.importedImages, 2);
        QCOMPARE(res.importedNotes, 1);
        QVERIFY(res.preservedLayout);
    }
};

QTEST_MAIN(TestFormats)
#include "test_formats.moc"
