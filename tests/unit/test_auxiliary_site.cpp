#include "powercommscada/project/AuxiliarySite.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QtEndian>

using namespace powercommscada::project;

namespace {
QJsonObject triangle()
{
    return QJsonDocument::fromJson(R"({
        "asset":{"version":"2.0"},
        "scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
        "buffers":[{"byteLength":39}],
        "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":3}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                     {"bufferView":1,"componentType":5121,"count":3,"type":"SCALAR"}]
    })").object();
}

QByteArray geometry()
{
    QByteArray data(36, '\0');
    qToLittleEndian<quint32>(0x3f800000, data.data() + 12);
    qToLittleEndian<quint32>(0x3f800000, data.data() + 28);
    data.append("\x00\x01\x02", 3);
    return data;
}

constexpr int MiB = 1024 * 1024;

QByteArray pack(const QJsonObject &document = triangle(), QByteArray bin = geometry(),
                int paddedJsonBytes = 0, int paddedBinBytes = 0)
{
    auto json = QJsonDocument(document).toJson(QJsonDocument::Compact);
    if (paddedJsonBytes > json.size()) json.resize(paddedJsonBytes, ' ');
    while (json.size() % 4) json.append(' ');
    while (bin.size() % 4) bin.append('\0');
    const auto binBytes = qMax<qsizetype>(paddedBinBytes, bin.size());
    QByteArray glb("glTF");
    glb.reserve(28 + json.size() + binBytes);
    const auto append = [&](quint32 n) {
        n = qToLittleEndian(n);
        glb.append(reinterpret_cast<const char *>(&n), sizeof(n));
    };
    append(2);
    append(28 + json.size() + binBytes);
    append(json.size());
    glb += "JSON";
    glb += json;
    append(binBytes);
    glb.append("BIN\0", 4);
    glb += bin;
    glb.resize(28 + json.size() + binBytes, '\0');
    return glb;
}

QJsonObject model(const QByteArray &bytes = pack())
{
    return {{"schemaVersion",1},{"stationId","station"},{"name","控制室"},
        {"glbBase64",QLatin1StringView(bytes.toBase64())},
        {"sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},
        {"calibration",QJsonObject{{"origin",QJsonArray{0,0,0}},{"axis",QJsonArray{0,1,-1}},
            {"east",0},{"north",0},{"height",-1},{"distance",4.8},{"bearing",90}}},
        {"anchors",QJsonArray{QJsonObject{{"equipmentId","meter"},{"point",QJsonArray{0,0,1}}}}}};
}

QJsonObject change(QJsonObject document, const char *key, int index, const char *field, const QJsonValue &value)
{
    auto array = document[key].toArray();
    auto row = array[index].toObject();
    row[field] = value;
    array[index] = row;
    document[key] = array;
    return document;
}

QByteArray sample(int bytes)
{
    const int jsonBytes = 2 * MiB, binBytes = bytes - 28 - jsonBytes;
    const auto data = change(triangle(), "buffers", 0, "byteLength", binBytes);
    return pack(data, geometry(), jsonBytes, binBytes);
}

QJsonObject asset(const QJsonObject &scene)
{
    return {{"sha256",scene["sha256"]},{"glbBase64",scene["glbBase64"]}};
}

QJsonObject zone(const QJsonObject &scene, const QString &id = QStringLiteral("zone.1"))
{
    auto result = asset(scene);
    result["id"] = id;
    result["name"] = "高压室";
    return result;
}
} // namespace

class AuxiliarySiteTest final : public QObject
{
    Q_OBJECT
private slots:
    void validatesSiteAndAnchors()
    {
        const auto site = model();
        QString error;
        QVERIFY2(validateAuxiliarySite(site, &error), qPrintable(error));
        auto invalid = site;
        invalid["extra"] = 0;
        QVERIFY(!validateAuxiliarySite(invalid));
        for (auto key : site.keys()) {
            invalid = site;
            invalid.remove(key);
            QVERIFY2(!validateAuxiliarySite(invalid), qPrintable(key));
        }
        invalid = site;
        invalid["anchors"] = QJsonArray{site["anchors"].toArray().first(),site["anchors"].toArray().first()};
        QVERIFY(!validateAuxiliarySite(invalid));
        QVERIFY(!validateAuxiliarySite(change(site,"anchors",0,"point",QJsonArray{0,1,1000001})));
        QVERIFY(!validateAuxiliarySite(change(site,"anchors",0,"equipmentId","bad/id")));
        QVERIFY(!validateAuxiliarySite(change(site,"anchors",0,"pointId","private")));
        const auto calibrated = [&](const char *field, QJsonValue value) {
            auto copy = site;
            auto cal = site["calibration"].toObject();
            cal[field] = value;
            copy["calibration"] = cal;
            return validateAuxiliarySite(copy);
        };
        QVERIFY(calibrated("axis",QJsonArray{.000001,1,0}));
        QVERIFY(!calibrated("axis",QJsonArray{0,999,0}));
        QVERIFY(!calibrated("axis",QJsonArray{1,2}));
        QVERIFY(!calibrated("distance",0));
        QVERIFY(!calibrated("bearing",360));
        QVERIFY(!calibrated("north",100000001));
        QVERIFY(!calibrated("unexpected",1));
    }

    void checksStationAndAggregateLimits()
    {
        const auto validate = [](const QJsonArray &models) {
            return validateAuxiliarySites({{"schemaVersion",1},{"models",models}});
        };
        QVERIFY(validate({model()}));
        QVERIFY(!validate({model(),model()}));
        auto second = model();
        second["stationId"] = "second";
        QVERIFY(!validate({model(),second}));
        second["anchors"] = QJsonArray{};
        QJsonArray models{model()};
        for (int i = 0; i < 7; ++i) {
            second["stationId"] = QString("site-%1").arg(i);
            models.append(second);
        }
        QVERIFY(validate(models));
        second["stationId"] = "ninth";
        models.append(second);
        QVERIFY(!validate(models));
        QVERIFY(!validateAuxiliarySites({{"schemaVersion",2},{"models",QJsonArray{}}}));
        QVERIFY(!validateAuxiliarySites({{"schemaVersion",1},{"models",QJsonArray{}},{"other",0}}));
    }

    void validatesZonesAndLods()
    {
        auto site = model();
        auto detail = zone(site);
        const auto remote = asset(model(pack(change(triangle(),"nodes",0,"name","远景"))));
        detail["far"] = remote;
        site["far"] = remote;
        site["zones"] = QJsonArray{detail};
        QVERIFY(validateAuxiliarySite(site));
        auto second = site;
        second["stationId"] = "second";
        second["anchors"] = QJsonArray{};
        QVERIFY(validateAuxiliarySites({{"schemaVersion",1},{"models",QJsonArray{site,second}}}));

        QByteArray bytes;
        QVERIFY(decodeAuxiliarySiteGlb(detail, &bytes));
        QCOMPARE(bytes, pack());
        QVERIFY(decodeAuxiliarySiteGlb(remote, &bytes));
        QCOMPARE(bytes, pack(change(triangle(),"nodes",0,"name","远景")));
        QVERIFY(!decodeAuxiliarySiteGlb({}, &bytes));
        QVERIFY(bytes.isEmpty());
        QVERIFY(!decodeAuxiliarySiteGlb(site, nullptr));

        const auto modifiedZone = [&](const char *key, QJsonValue value) {
            return validateAuxiliarySite(change(site,"zones",0,key,value));
        };
        QVERIFY(modifiedZone("far", QJsonValue::Undefined));
        for (auto field : {"id","name","sha256","glbBase64"})
            QVERIFY(!modifiedZone(field, QJsonValue::Undefined));
        QVERIFY(!modifiedZone("id","outside/1"));
        QVERIFY(!modifiedZone("name","  "));
        QVERIFY(modifiedZone("name", QString(96, u'层')));
        QVERIFY(!modifiedZone("name", QString(97, u'层')));
        QVERIFY(!modifiedZone("name","bad\nname"));
        QVERIFY(!modifiedZone("calibration",site["calibration"]));
        QVERIFY(!modifiedZone("uploadId","temporary"));
        QVERIFY(!modifiedZone("sha256",remote["sha256"]));
        QVERIFY(!modifiedZone("glbBase64",remote["glbBase64"]));
        auto extra = remote;
        extra["far"] = remote;
        auto mismatch = remote;
        mismatch["sha256"] = site["sha256"];
        for (const auto &invalid : QJsonArray{QJsonValue::Null, QJsonArray{}, QJsonObject{}, extra, mismatch,
                                             asset(model("not-glb")), detail}) {
            QVERIFY(!modifiedZone("far",invalid));
            auto bad = site;
            bad["far"] = invalid;
            QVERIFY(!validateAuxiliarySite(bad));
        }
        for (const auto &invalid : QJsonArray{QJsonValue::Null, QJsonObject{}, QJsonArray{0}, QJsonArray{detail,detail}}) {
            auto bad = site;
            bad["zones"] = invalid;
            QVERIFY(!validateAuxiliarySite(bad));
        }
        QJsonArray zones;
        for (int i = 0; i < 12; ++i) zones.append(zone(site, QString("z%1").arg(i)));
        site["zones"] = zones;
        QVERIFY(validateAuxiliarySite(site));
        zones.append(detail);
        site["zones"] = zones;
        QVERIFY(!validateAuxiliarySite(site));
    }

    void acceptsExactFileLimitAndRejectsOneByteMore()
    {
        auto bytes = sample(100 * MiB);
        QCOMPARE(bytes.size(), 100 * MiB);
        QString error;
        QVERIFY2(validateAuxiliarySite(model(bytes), &error), qPrintable(error));
        // Both payloads encode to 139810136 bytes. Reject on capacity before
        // attempting to parse the now unaligned GLB.
        bytes.append('\0');
        QVERIFY(!validateAuxiliarySite(model(bytes), &error));
        QVERIFY2(error.contains("100 MiB"), qPrintable(error));
    }

    void countsAllEmbeddedFilesAcrossStations()
    {
        auto site = model(sample(8 * MiB));
        const auto remote = asset(site);
        site["far"] = remote;
        QJsonArray zones;
        for (int i = 0; i < 7; ++i) {
            auto part = zone(site, QString("part-%1").arg(i));
            part["far"] = remote;
            zones.append(part);
        }
        site["zones"] = zones;
        QString error;
        QVERIFY2(validateAuxiliarySite(site, &error), qPrintable(error));
        auto second = model();
        second["stationId"] = "second";
        second["anchors"] = QJsonArray{};
        QVERIFY(!validateAuxiliarySites({{"schemaVersion",1},{"models",QJsonArray{site,second}}}, &error));
        QVERIFY2(error.contains("128 MiB"), qPrintable(error));
        zones.append(zone(second));
        site["zones"] = zones;
        QVERIFY(!validateAuxiliarySite(site, &error));
        QVERIFY2(error.contains("128 MiB"), qPrintable(error));
    }

    void rejectsInvalidBytesAndDigest()
    {
        auto site = model();
        site["sha256"] = QString(64, u'0');
        QVERIFY(!validateAuxiliarySite(site));
        site = model();
        site["glbBase64"] = site["glbBase64"].toString() + "    ";
        QVERIFY(!validateAuxiliarySite(site));
        const auto good = pack();
        for (int offset : {0,4,8,12,16,int(good.size())-48,int(good.size())-44}) {
            auto bytes = good;
            qToLittleEndian<quint32>(0xffffffff,bytes.data()+offset);
            QVERIFY(!validateAuxiliarySite(model(bytes)));
        }
        auto bin = geometry();
        bin[38] = 3;
        QVERIFY(!validateAuxiliarySite(model(pack(triangle(),bin))));
        bin = geometry();
        qToLittleEndian<quint32>(0x7fc00000,bin.data());
        QVERIFY(!validateAuxiliarySite(model(pack(triangle(),bin))));
        QVERIFY(!validateAuxiliarySite(model(pack(triangle(), geometry(), 2 * MiB + 4))));
        site = model(sample(4 * MiB));
        auto text = site["glbBase64"].toString();
        QVERIFY(text.endsWith("AA=="));
        text[text.size()-3] = u'B'; // Invalid unused bits encode the same last byte.
        site["glbBase64"] = text;
        QVERIFY(!validateAuxiliarySite(site));
    }

    void rejectsUnsafeOrUnsupportedData()
    {
        const auto source = triangle();
        for (const auto *key : {"animations","textures","images","skins","extras","extensions","cameras"}) {
            auto bad = source;
            bad[key] = QJsonArray{};
            QVERIFY2(!validateAuxiliarySite(model(pack(bad))), key);
        }
        for (const auto &bad : {
            change(source,"buffers",0,"uri","external.bin"),
            change(source,"bufferViews",0,"byteOffset",2147483647),
            change(source,"bufferViews",0,"byteStride",252),
            change(source,"bufferViews",1,"byteStride",4),
            change(source,"accessors",0,"sparse",QJsonObject{}),
            change(source,"accessors",0,"count",2147483647),
            change(source,"accessors",0,"byteOffset",1),
            change(source,"accessors",1,"count",2),
            change(source,"nodes",0,"children",QJsonArray{0}),
            change(source,"nodes",0,"rotation",QJsonArray{0,0,0,0}),
            change(source,"scenes",0,"nodes",QJsonArray{0,0}),
            change(source,"meshes",0,"weights",QJsonArray{1})})
            QVERIFY(!validateAuxiliarySite(model(pack(bad))));
    }

    void countsExpandedPrimitivesAndDepth()
    {
        auto data = triangle();
        auto primitives = data["meshes"].toArray().first().toObject()["primitives"].toArray();
        primitives.append(primitives.first());
        data = change(data,"meshes",0,"primitives",primitives);
        QJsonArray nodes, roots;
        for (int i = 0; i <= 1024; ++i) {
            nodes.append(QJsonObject{{"mesh",0}});
            roots.append(i);
        }
        data["nodes"] = nodes;
        QVERIFY(!validateAuxiliarySite(model(pack(change(data,"scenes",0,"nodes",roots)))));
        nodes.removeLast();
        roots.removeLast();
        data["nodes"] = nodes;
        QVERIFY(validateAuxiliarySite(model(pack(change(data,"scenes",0,"nodes",roots)))));
        nodes = QJsonArray{QJsonObject{{"mesh",0}}};
        for (int i = 1; i <= 32; ++i) nodes.append(QJsonObject{{"children",QJsonArray{i-1}}});
        data["nodes"] = nodes;
        QVERIFY(!validateAuxiliarySite(model(pack(change(data,"scenes",0,"nodes",QJsonArray{32})))));
        nodes.removeLast();
        data["nodes"] = nodes;
        QVERIFY(validateAuxiliarySite(model(pack(change(data,"scenes",0,"nodes",QJsonArray{31})))));
    }

    void countsExpandedVerticesTrianglesAndNodes()
    {
        auto data = triangle();
        constexpr int positions = 4001 * 12, indices = 6003;
        data = change(data,"buffers",0,"byteLength",positions + indices);
        data = change(data,"bufferViews",0,"byteLength",positions);
        data = change(data,"bufferViews",1,"byteOffset",positions);
        data = change(data,"bufferViews",1,"byteLength",indices);
        data = change(data,"accessors",0,"count",4000);
        data = change(data,"accessors",1,"count",6000);
        QJsonArray nodes, roots;
        for (int i = 0; i < 2048; ++i) {
            nodes.append(i < 1000 ? QJsonObject{{"mesh",0}} : QJsonObject{});
            roots.append(i);
        }
        data["nodes"] = nodes;
        data = change(data,"scenes",0,"nodes",roots);
        const auto valid = [](const QJsonObject &value) {
            return validateAuxiliarySite(model(pack(value, QByteArray(positions + indices, '\0'))));
        };
        QVERIFY(valid(data));
        QVERIFY(!valid(change(data,"accessors",0,"count",4001)));
        QVERIFY(!valid(change(data,"accessors",1,"count",6003)));
        QVERIFY(!valid(change(data,"accessors",1,"max",QJsonArray{4000000})));
        nodes.append(QJsonObject{});
        roots.append(2048);
        data["nodes"] = nodes;
        QVERIFY(!valid(change(data,"scenes",0,"nodes",roots)));
    }

    void shippedStaticExamples()
    {
        for (const auto *name : {"water","environment","monitoring","lighting","security","fire","overview"}) {
            const auto relative = QByteArray("../../web/features/auxiliary/spatial/") + name + "/Scene.glb";
            QFile file(QFINDTESTDATA(relative.constData()));
            QVERIFY2(file.open(QIODevice::ReadOnly), name);
            QString error;
            QVERIFY2(validateAuxiliarySite(model(file.readAll()), &error), qPrintable(QString::fromLatin1(name) + " " + error));
        }
    }
};

QTEST_GUILESS_MAIN(AuxiliarySiteTest)
#include "test_auxiliary_site.moc"
