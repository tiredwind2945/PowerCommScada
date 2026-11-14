#include "audit_archive_query_fixture.h"
#include "powercommscada/identity/audit/AuditArchiveQuery.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <algorithm>
using namespace powercommscada::identity::audit;
namespace {
QByteArray hash(QByteArrayView bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
QJsonObject object(const QByteArray &bytes){return QJsonDocument::fromJson(bytes).object();}
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
}
class TestAuditArchiveQuery:public QObject {
    Q_OBJECT
private slots:
    void scopeAndCombinedFiltersApplyBeforeLimit(){
        const auto bytes=AuditRetention::encode(audit_query_fixture::archive());QVERIFY(!bytes.isEmpty());const auto pin=hash(bytes);
        AuditArchiveFilter f;QVERIFY(AuditArchiveQuery::read(bytes,pin,f).isEmpty());
        f.scope="project";f.projectId="project-a";f.limit=1;f.category="performance";f.level="warning";
        f.action="network.channel.window.warning";f.moduleId="integration.forward.network";f.actorId="system";
        f.subjectId="channel-a";f.requestId="request-shared";f.taskId="task-a";f.commandId="command-a";
        f.reasonCode="sample_window";f.sourceId="source-a";f.configRevision="revision-a";f.outcome="success";
        f.fromUtc="2025-01-01T00:00:01.000Z";f.untilUtc="2025-01-01T00:00:02.000Z";
        auto result=object(AuditArchiveQuery::read(bytes,pin,f));QCOMPARE(result["returnedCount"],QJsonValue(1));
        auto row=result["records"].toArray().first().toObject();QCOMPARE(row["sequence"],QJsonValue("9007199254740996"));
        QCOMPARE(row["categories"].toArray().size(),2);QCOMPARE(row["level"],QJsonValue("warning"));
        PreparedAuditEvent restored;QVERIFY(AuditWriter::decodeCanonical(json(row["event"].toObject()),row["payloadSha256"].toString().toLatin1(),&restored));
        QCOMPARE(restored.event.details["sampledNanos"],QJsonValue(999999999));QCOMPARE(restored.event.details["receivedBytes"],QJsonValue("18446744073709551615"));
        f.stableId="missing";QCOMPARE(object(AuditArchiveQuery::read(bytes,pin,f))["returnedCount"],QJsonValue(0));
        f={};f.scope="instance";result=object(AuditArchiveQuery::read(bytes,pin,f));QCOMPARE(result["returnedCount"],QJsonValue(2));
        for(const auto &v:result["records"].toArray())QVERIFY(v.toObject()["event"].toObject()["projectId"].toString().isEmpty());
        f.projectId="project-a";QVERIFY(AuditArchiveQuery::read(bytes,pin,f).isEmpty());
    }
    void orderCursorAndOriginalUint64StayStable(){
        const auto archive=audit_query_fixture::archive();const auto bytes=AuditRetention::encode(archive);const auto pin=hash(bytes);
        for(const auto &order:{"asc","desc"}){
            AuditArchiveFilter f;f.scope="all";f.order=order;f.limit=2;QString cursor;QStringList seen;
            do{const auto page=object(AuditArchiveQuery::read(bytes,pin,f,cursor));QVERIFY(!page.isEmpty());
                for(const auto &v:page["records"].toArray())seen.push_back(v.toObject()["sequence"].toString());
                cursor=page["nextCursor"].toString();QCOMPARE(page["hasMore"].toBool(),!cursor.isEmpty());
            }while(!cursor.isEmpty());
            QStringList expected;for(const auto &r:archive.records)expected.push_back(QString::number(r.sequence));
            if(f.order==u"desc")std::reverse(expected.begin(),expected.end());QCOMPARE(seen,expected);
        }
        AuditArchiveFilter f;f.scope="all";f.fromUtc="2025-01-01T00:00:01.000Z";f.untilUtc="2025-01-01T00:00:02.000Z";
        QCOMPARE(object(AuditArchiveQuery::read(bytes,pin,f))["returnedCount"],QJsonValue(3));
    }
    void cursorCannotCrossArchiveFilterOrCatalog(){
        auto a=audit_query_fixture::archive();const auto bytes=AuditRetention::encode(a),pin=hash(bytes);
        AuditArchiveFilter f;f.scope="all";f.limit=1;const auto first=object(AuditArchiveQuery::read(bytes,pin,f));const auto cursor=first["nextCursor"].toString();QVERIFY(!cursor.isEmpty());
        for(int change=0;change<4;++change){auto different=f;
            if(change==0)different.limit=2;if(change==1)different.order="desc";if(change==2)different.category="network";if(change==3){different.scope="project";different.projectId="project-a";}
            QString error;QVERIFY(AuditArchiveQuery::read(bytes,pin,different,cursor,&error).isEmpty());QCOMPARE(error,QString("QUERY_CURSOR_MISMATCH"));
        }
        a.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);const auto other=AuditRetention::encode(a);
        QVERIFY(AuditArchiveQuery::read(other,hash(other),f,cursor).isEmpty());
        auto envelope=object(QByteArray::fromBase64(cursor.toLatin1(),QByteArray::Base64UrlEncoding));
        envelope["filterSha256"]=QString(64,'0');const auto altered=json(envelope).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals);
        QVERIFY(AuditArchiveQuery::read(bytes,pin,f,QString::fromLatin1(altered)).isEmpty());
        envelope["filterSha256"]=first["filterSha256"];envelope["lastSequence"]="18446744073709551615";
        QString error;QVERIFY(AuditArchiveQuery::read(bytes,pin,f,QString::fromLatin1(json(envelope).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals)),&error).isEmpty());
        QCOMPARE(error,QString("QUERY_CURSOR_ROW_MISSING"));
        QVERIFY(AuditArchiveQuery::read(bytes,pin,f,cursor+'=').isEmpty());QVERIFY(AuditArchiveQuery::read(bytes,pin,f,QString(769,'a')).isEmpty());
        QCOMPARE(first["classificationSha256"],QJsonValue(QString::fromLatin1(auditClassificationDigest())));
    }
    void everyRecordIsVerifiedBeforeAnyPage(){
        auto a=audit_query_fixture::archive();auto bytes=AuditRetention::encode(a);AuditArchiveFilter f;f.scope="all";f.limit=1;
        QVERIFY(!bytes.isEmpty());
        QVERIFY(AuditArchiveQuery::read(bytes,QByteArray(64,'0'),f).isEmpty());
        auto encoded=object(bytes);auto records=encoded["records"].toArray();QVERIFY(!records.isEmpty());auto last=records.last().toObject();
        auto event=last["event"].toObject();event["actorId"]="changed";last["event"]=event;records[records.size()-1]=last;encoded["records"]=records;
        bytes=json(encoded);QString error;QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f,{},&error).isEmpty());QCOMPARE(error,QString("ARCHIVE_PIN_OR_CONTENT_INVALID"));
        bytes=AuditRetention::encode(a);
        for(int limit:{0,101}){f.limit=limit;QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f).isEmpty());}f.limit=1;
        f.category="secret";QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f).isEmpty());f.category.clear();
        f.fromUtc="2025-01-01T00:00:01Z";QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f).isEmpty());
        f.fromUtc="2025-01-01T00:00:01.000Z";f.untilUtc=f.fromUtc;QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f).isEmpty());
        f.untilUtc.clear();f.requestId="contains/unsafe";QVERIFY(AuditArchiveQuery::read(bytes,hash(bytes),f).isEmpty());
    }
    void fullArchiveStillReturnsOneBoundedPage(){
        const auto bytes=AuditRetention::encode(audit_query_fixture::archive(1000));QVERIFY(!bytes.isEmpty());
        AuditArchiveFilter f;f.scope="all";f.limit=100;const auto page=AuditArchiveQuery::read(bytes,hash(bytes),f);
        QVERIFY(!page.isEmpty());QVERIFY(page.size()<=AuditArchiveQuery::MaximumResponseBytes);
        QCOMPARE(object(page)["returnedCount"],QJsonValue(100));QVERIFY(object(page)["hasMore"].toBool());
    }
};
QTEST_APPLESS_MAIN(TestAuditArchiveQuery)
#include "test_audit_archive_query.moc"
