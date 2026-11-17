#include "powercommscada/integration/forward/ConfigPublication.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {

ForwardConfigContext context()
{
    ForwardConfigContext result;
    result.projectId = QStringLiteral("project-a");
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.sessionEpoch = 7;
    result.publicationId = QStringLiteral("publication-1");
    result.configRevision = QStringLiteral("revision-4");
    result.modelSha256 = QCryptographicHash::hash(
        QByteArrayLiteral("{}"), QCryptographicHash::Sha256).toHex();
    return result;
}

QJsonDocument example(const char *name)
{
    QFile file(QString::fromLatin1(FORWARD_CONTRACT_DIR) +
               QStringLiteral("/examples/") + QString::fromLatin1(name)
               + QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.readAll());
}

} // namespace

class TestForwardConfigPublication : public QObject
{
    Q_OBJECT
private slots:
    void writesSharedPrepareAndActivateExamples();
    void readsSharedResultExamples();
    void rejectsWrongDigestAndFalseAppliedResult();
    void declaresActualRuntimeModelVersion();
};

void TestForwardConfigPublication::declaresActualRuntimeModelVersion()
{
    PrepareForwardConfig request{context(), {}, QStringLiteral("user-1"), {}, QByteArrayLiteral("{\"schemaVersion\":7}")};
    request.context.modelSha256=QCryptographicHash::hash(request.projectModelJson,QCryptographicHash::Sha256).toHex();
    QByteArray payload;QVERIFY(ForwardConfigCodec::encodePrepare(request,&payload));
    QCOMPARE(QJsonDocument::fromJson(payload).object()["modelSchemaVersion"],QJsonValue(7));
}

void TestForwardConfigPublication::writesSharedPrepareAndActivateExamples()
{
    const PrepareForwardConfig request{context(), {}, QStringLiteral("user-1"),
                                       {}, QByteArrayLiteral("{}")};
    QByteArray payload;
    QVERIFY(ForwardConfigCodec::encodePrepare(request, &payload));
    QVERIFY(!example("prepare-config").isNull());
    QCOMPARE(QJsonDocument::fromJson(payload), example("prepare-config"));
    QVERIFY(ForwardConfigCodec::encodeActivate(request.context, &payload));
    QCOMPARE(QJsonDocument::fromJson(payload), example("activate-config"));
}

void TestForwardConfigPublication::readsSharedResultExamples()
{
    for (const char *name : {"config-result-prepared", "config-result-applied"}) {
        QFile file(QString::fromLatin1(FORWARD_CONTRACT_DIR) +
                   QStringLiteral("/examples/") + QString::fromLatin1(name)
                   + QStringLiteral(".json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        ForwardConfigResult result;
        QVERIFY(ForwardConfigCodec::decodeResult(file.readAll(), &result));
        QCOMPARE(result.context.projectId, QStringLiteral("project-a"));
        QCOMPARE(result.context.configRevision, QStringLiteral("revision-4"));
        if (QString::fromLatin1(name).endsWith(QStringLiteral("applied"))) {
            QCOMPARE(result.phase, ForwardConfigPhase::Applied);
            QCOMPARE(result.actualRevision, QStringLiteral("revision-4"));
        } else {
            QCOMPARE(result.phase, ForwardConfigPhase::Prepared);
            QVERIFY(result.actualRevision.isEmpty());
        }
    }
}

void TestForwardConfigPublication::rejectsWrongDigestAndFalseAppliedResult()
{
    PrepareForwardConfig request{context(), {}, QStringLiteral("user-1"),
                                 {}, QByteArrayLiteral("{}")};
    request.context.modelSha256 = QByteArray(64, '0');
    QByteArray payload;
    QVERIFY(!ForwardConfigCodec::encodePrepare(request, &payload));
    QJsonObject fake = example("config-result-applied").object();
    fake.insert(QStringLiteral("actualRevision"), QStringLiteral("revision-3"));
    ForwardConfigResult result;
    QVERIFY(!ForwardConfigCodec::decodeResult(
        QJsonDocument(fake).toJson(QJsonDocument::Compact), &result));
    fake = example("config-result-applied").object();
    fake.insert(QStringLiteral("sessionEpoch"), QStringLiteral("0"));
    QVERIFY(!ForwardConfigCodec::decodeResult(
        QJsonDocument(fake).toJson(QJsonDocument::Compact), &result));
}

QTEST_GUILESS_MAIN(TestForwardConfigPublication)
#include "test_forward_config_publication.moc"
