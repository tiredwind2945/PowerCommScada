#include "powercommscada/integration/forward/ConfigState.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
using namespace powercommscada::integration::forward_;
class TestConfigState : public QObject {
    Q_OBJECT
private slots:
    void strictProofAndUnknown() {
        ConfigStateQuery query{"request-1", "project-1", "node-1", "instance-1", 7};
        QByteArray encoded; QVERIFY(ConfigStateCodec::encodeQuery(query, &encoded));
        auto object = QJsonDocument::fromJson(encoded).object();
        object["messageType"] = "ConfigState"; object["state"] = "committed";
        object["publicationId"] = "publication-1"; object["actualRevision"] = "revision-1";
        object["modelSha256"] = QString(64, 'a');
        ConfigState proof;
        QVERIFY(ConfigStateCodec::decodeState(QJsonDocument(object).toJson(), &proof));
        QVERIFY(proof.committed); QVERIFY(ConfigStateCodec::matches(proof.query, query));
        auto changed = query; changed.sessionEpoch++;
        QVERIFY(!ConfigStateCodec::matches(proof.query, changed));
        changed = query; changed.requestId = "replayed";
        QVERIFY(!ConfigStateCodec::matches(proof.query, changed));
        for (const auto &field : {"publicationId", "actualRevision", "modelSha256"}) {
            auto bad = object; bad[field] = "";
            QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(bad).toJson(), &proof));
        }
        for (const auto &field : {"requestId", "publicationId", "actualRevision", "modelSha256"}) {
            auto bad = object; bad[field] = bad[field].toString() + '\n';
            QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(bad).toJson(), &proof));
        }
        auto extra = object; extra["approved"] = true;
        QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(extra).toJson(), &proof));
        auto epoch = object; epoch["sessionEpoch"] = "07";
        QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(epoch).toJson(), &proof));
        epoch["sessionEpoch"] = "18446744073709551616";
        QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(epoch).toJson(), &proof));
        object["state"] = "unknown";
        QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(object).toJson(), &proof));
        for (const auto &field : {"publicationId", "actualRevision", "modelSha256"}) object[field] = QJsonValue::Null;
        QVERIFY(ConfigStateCodec::decodeState(QJsonDocument(object).toJson(), &proof));
        QVERIFY(!proof.committed); QVERIFY(proof.modelSha256.isEmpty()); QVERIFY(!proof.empty);
        object["state"]="empty"; QVERIFY(ConfigStateCodec::decodeState(QJsonDocument(object).toJson(), &proof));
        QVERIFY(proof.empty); QVERIFY(!proof.committed);
        object["actualRevision"]="revision-1"; QVERIFY(!ConfigStateCodec::decodeState(QJsonDocument(object).toJson(), &proof));
    }
};
QTEST_APPLESS_MAIN(TestConfigState)
#include "test_config_state.moc"
