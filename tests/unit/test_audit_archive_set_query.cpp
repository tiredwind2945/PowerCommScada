#include "powercommscada/identity/audit/AuditArchiveSetQuery.h"
#include "audit_archive_query_fixture.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QtTest>
using namespace powercommscada::identity::audit;
namespace {
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray hash(QByteArrayView v){return QCryptographicHash::hash(v,QCryptographicHash::Sha256).toHex();}
QJsonObject object(const QByteArray &v){return QJsonDocument::fromJson(v).object();}
struct Fixture {
    QMap<QString,QByteArray> files;
    Fixture(){
        auto a=audit_query_fixture::archive();auto b=a;b.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);
        a.records=a.records.mid(0,4);b.records=b.records.mid(2);
        files["a.json"]=AuditRetention::encode(a);files["z.json"]=AuditRetention::encode(b);
    }
    QByteArray manifest() const {
        QJsonArray entries;for(auto it=files.cbegin();it!=files.cend();++it)
            entries.append(QJsonObject{{"archiveFile",it.key()},{"archiveSha256",QString::fromLatin1(hash(it.value()))}});
        return json({{"schemaVersion",1},{"recordType","auditRetentionSet"},{"targetSha256",QString(64,'a')},{"archives",entries}});
    }
    QByteArray read(const AuditArchiveFilter &filter,QString cursor={},QString *error=nullptr) const {
        const auto data=manifest();return AuditArchiveSetQuery::read(data,hash(data),[&](const QString &name,qsizetype){return files.value(name);},filter,cursor,error);
    }
};
AuditArchiveFilter all(int limit=50){AuditArchiveFilter f;f.scope="all";f.limit=limit;return f;}
}
class TestAuditArchiveSetQuery:public QObject {
    Q_OBJECT
private slots:
    void mergesOverlapWithOriginalProvenance(){
        Fixture set;const auto result=object(set.read(all()));QCOMPARE(result["recordType"],QJsonValue("auditRetentionSetQuery"));
        QCOMPARE(result["coverage"],QJsonValue("listedArchivesOnly"));QCOMPARE(result["archives"].toArray().size(),2);
        const auto rows=result["records"].toArray();QCOMPARE(rows.size(),7);
        for(int i=0;i<rows.size();++i){const auto r=rows[i].toObject();QCOMPARE(r["sequence"].toString(),QString::number(9007199254740993ULL+i));
            QCOMPARE(r["archiveSha256s"].toArray().size(),i==2||i==3?2:1);
            QCOMPARE(r["payloadSha256"].toString().toLatin1(),hash(json(r["event"].toObject())));
            QCOMPARE(r["event"].toObject()["details"].toObject()["currentDisplayName"].toString(),QString::fromUtf8("通道采样核查"));
        }
    }
    void pagesBothOrdersAndScopeBeforeLimit(){
        Fixture set;
        for(const auto &order:{QString("asc"),QString("desc")}){
            auto f=all(2);f.order=order;QString cursor;QStringList rows;
            do {const auto result=object(set.read(f,cursor));QVERIFY(!result.isEmpty());
                for(const auto &r:result["records"].toArray())rows.push_back(r.toObject()["sequence"].toString());
                cursor=result["nextCursor"].toString();QVERIFY(rows.size()<=7);
            }while(!cursor.isEmpty());
            QCOMPARE(rows.size(),7);for(int i=0;i<7;++i)QCOMPARE(rows[i],QString::number(9007199254740993ULL+(order==u"asc"?i:6-i)));
        }
        auto f=all(1);f.scope="project";f.projectId="project-a";f.category="performance";f.level="warning";
        const auto r=object(set.read(f));QCOMPARE(r["returnedCount"],QJsonValue(1));QVERIFY(!r["hasMore"].toBool());
        QCOMPARE(r["records"].toArray()[0].toObject()["event"].toObject()["stableId"],QJsonValue("archive-row-3"));
        f=all();f.scope="instance";QCOMPARE(object(set.read(f))["returnedCount"],QJsonValue(2));
    }
    void validatesEveryFileAndRejectsMixedTargets(){
        Fixture set;auto f=all(1);f.scope="project";f.projectId="project-a";
        auto original=set.files["z.json"];auto broken=object(original);auto rows=broken["records"].toArray();
        auto tail=rows.last().toObject();auto event=tail["event"].toObject();event["actorId"]="tampered";tail["event"]=event;rows[rows.size()-1]=tail;broken["records"]=rows;
        set.files["z.json"]=json(broken);AuditRetentionArchive damaged;QVERIFY(!AuditRetention::decode(set.files["z.json"],&damaged));QString error;QVERIFY(set.read(f,{},&error).isEmpty());QCOMPARE(error,QString("SET_ARCHIVE_PIN_OR_CONTENT_INVALID"));
        set.files["z.json"]=original;AuditRetentionArchive a;QVERIFY(AuditRetention::decode(original,&a));
        a.targetSha256=QByteArray(64,'b');set.files["z.json"]=AuditRetention::encode(a);
        QVERIFY(set.read(f,{},&error).isEmpty());QCOMPARE(error,QString("SET_ARCHIVE_IDENTITY_MISMATCH"));
        set.files["z.json"]=original;QVERIFY(AuditRetention::decode(set.files["a.json"],&a));const auto duplicateId=a.archiveId;
        QVERIFY(AuditRetention::decode(original,&a));a.archiveId=duplicateId;set.files["z.json"]=AuditRetention::encode(a);
        QVERIFY(set.read(f,{},&error).isEmpty());QCOMPARE(error,QString("SET_ARCHIVE_IDENTITY_MISMATCH"));
    }
    void refusesSequenceAndStableIdentityConflictsOutsideFilter(){
        Fixture set;AuditRetentionArchive a;QVERIFY(AuditRetention::decode(set.files["z.json"],&a));
        auto &r=a.records[0];auto e=r.record.event;e.actorId="changed";
        QVERIFY(AuditWriter::prepare(e,&r.record,nullptr,r.record.stableId));set.files["z.json"]=AuditRetention::encode(a);
        auto f=all();f.scope="instance";QString error;
        QVERIFY(set.read(f,{},&error).isEmpty());QCOMPARE(error,QString("SET_RECORD_CONFLICT"));
        set=Fixture{};QVERIFY(AuditRetention::decode(set.files["z.json"],&a));a.records=a.records.mid(4);QCOMPARE(a.records.size(),1);
        QVERIFY(AuditWriter::prepare(a.records[0].record.event,&a.records[0].record,nullptr,"archive-row-0"));
        set.files["z.json"]=AuditRetention::encode(a);QVERIFY(!set.files["z.json"].isEmpty());
        QVERIFY(set.read(f,{},&error).isEmpty());QCOMPARE(error,QString("SET_RECORD_CONFLICT"));
    }
    void cursorBindsWholeSetAndSingleFileCursorsStaySeparate(){
        Fixture set;const auto f=all(1);const auto first=object(set.read(f));const auto cursor=first["nextCursor"].toString();QVERIFY(!cursor.isEmpty());
        QVERIFY(!set.read(f,cursor).isEmpty());auto changed=f;changed.limit=2;QVERIFY(set.read(changed,cursor).isEmpty());
        changed=f;changed.order="desc";QVERIFY(set.read(changed,cursor).isEmpty());
        const auto one=set.files["a.json"];const auto single=object(AuditArchiveQuery::read(one,hash(one),f));
        QVERIFY(set.read(f,single["nextCursor"].toString()).isEmpty());QVERIFY(AuditArchiveQuery::read(one,hash(one),f,cursor).isEmpty());
        auto raw=QByteArray::fromBase64(cursor.toLatin1(),QByteArray::Base64UrlEncoding);auto o=object(raw);o["lastSequence"]="18446744073709551615";
        QVERIFY(set.read(f,QString::fromLatin1(json(o).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals))).isEmpty());
        o=object(raw);o["filterSha256"]=QString(64,'0');QVERIFY(set.read(f,QString::fromLatin1(json(o).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals))).isEmpty());
        set.files.remove("z.json");QVERIFY(set.read(f,cursor).isEmpty());
    }
    void validatesManifestBeforeAnyReadsAndBoundsLoader(){
        Fixture set;int calls=0;const auto loader=[&](const QString &name,qsizetype maximum){++calls;Q_ASSERT(maximum<=AuditRetention::MaximumArchiveBytes);return set.files.value(name);};
        const auto data=set.manifest();QVERIFY(AuditArchiveSetQuery::read(data,QByteArray(64,'0'),loader,all()).isEmpty());QCOMPARE(calls,0);
        for(const auto &name:{QString("../a.json"),QString("/a.json"),QString("a/b.json"),QString("bad\\name.json"),QString(129,'a')+".json"}){
            auto o=object(data);auto entries=o["archives"].toArray();auto e=entries[0].toObject();e["archiveFile"]=name;entries[0]=e;o["archives"]=entries;
            const auto invalid=json(o);QVERIFY(AuditArchiveSetQuery::read(invalid,hash(invalid),loader,all()).isEmpty());QCOMPARE(calls,0);
        }
        auto o=object(data);auto entries=o["archives"].toArray();entries=QJsonArray{entries[1],entries[0]};o["archives"]=entries;
        auto invalid=json(o);QVERIFY(AuditArchiveSetQuery::read(invalid,hash(invalid),loader,all()).isEmpty());QCOMPARE(calls,0);
        invalid=data+'\n';QVERIFY(AuditArchiveSetQuery::read(invalid,hash(invalid),loader,all()).isEmpty());QCOMPARE(calls,0);
        QString error;QVERIFY(AuditArchiveSetQuery::read(data,hash(data),[](const QString &,qsizetype maximum){return QByteArray(maximum+1,'x');},all(),{},&error).isEmpty());
        QCOMPARE(error,QString("SET_BYTE_LIMIT"));
        QVERIFY(AuditArchiveSetQuery::read(data,hash(data),[](const QString &,qsizetype){return QByteArray{};},all()).isEmpty());
    }
    void boundsCountAndRetainsEmptyArchives(){
        Fixture set;set.files.clear();
        for(int i=0;i<32;++i){auto a=audit_query_fixture::archive(0);set.files[QString("part-%1.json").arg(i,2,10,QChar('0'))]=AuditRetention::encode(a);}
        const auto result=object(set.read(all()));QCOMPARE(result["archives"].toArray().size(),32);QCOMPARE(result["returnedCount"],QJsonValue(0));QVERIFY(!result["hasMore"].toBool());
        set.files["part-32.json"]=AuditRetention::encode(audit_query_fixture::archive(0));QVERIFY(set.read(all()).isEmpty());
        set.files.clear();QVERIFY(set.read(all()).isEmpty());
    }
    void multipleFullArchivesStillProduceOneBoundedPage(){
        Fixture set;set.files.clear();auto a=audit_query_fixture::archive(1000);QCOMPARE(a.records.size(),1000);
        set.files["a.json"]=AuditRetention::encode(a);a.archiveId=QUuid::createUuid().toString(QUuid::WithoutBraces);
        for(auto &r:a.records){r.sequence+=1000;QVERIFY(AuditWriter::prepare(r.record.event,&r.record,nullptr,r.record.stableId+"-next"));}
        a.scannedThrough+=1000;set.files["z.json"]=AuditRetention::encode(a);QVERIFY(!set.files["z.json"].isEmpty());
        const auto output=set.read(all(100));QVERIFY(!output.isEmpty());QVERIFY(output.size()<=AuditArchiveQuery::MaximumResponseBytes);
        QCOMPARE(object(output)["returnedCount"],QJsonValue(100));QVERIFY(object(output)["hasMore"].toBool());
    }
};
QTEST_APPLESS_MAIN(TestAuditArchiveSetQuery)
#include "test_audit_archive_set_query.moc"
