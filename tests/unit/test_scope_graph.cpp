#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/identity/AuthorizationModels.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTest>
using namespace powercommscada::identity;
namespace {
ScopeGraph graph() {
    ScopeGraph g; g.projectId="project"; g.revisionId="revision"; g.graphVersion=9007199254740993ULL;
    g.iamVersion=7; g.directoryRowVersion=3; g.assignmentRowVersion=2;
    g.stations={{"station"},{"other-station"}};
    g.areas={{"building","station",""},{"room","station","building"},{"other-area","other-station",""}};
    g.equipment={{"device","station","room"},{"reference-device","other-station","other-area"}};
    g.points={{"point",PointOwnerType::Equipment,"device",false},{"unassigned",PointOwnerType::Unassigned,"",false},
              {"retired",PointOwnerType::Equipment,"device",true}}; return g;
}
RoleBinding grant(ScopeType type,QString id,QSet<QString> permissions) {
    RoleBinding b; b.subjectId="user"; b.roleId="role"; b.projectId="project"; b.scopeType=type;
    b.scopeId=id; b.permissions=permissions; return b;
}
const auto now=QDateTime::fromString("2026-10-23T00:00:00Z",Qt::ISODate);
}
class ScopeGraphTest : public QObject {
    Q_OBJECT
private slots:
    void importedHundredThousandPointsKeepLongOwnerIdentities(){
        auto g=graph();g.points.clear();const QString owner="e-"+QString(62,'a');
        g.equipment.append({owner,"station","room"});
        for(int i=0;i<100000;++i)g.points.append({QString("p-%1").arg(i,62,16,QChar('0')),PointOwnerType::Equipment,owner,i%2==0});
        const auto bytes=encodeScopeGraph(g);QVERIFY2(!bytes.isEmpty(),"Normal imported IDs and equipment ownership must fit the bounded security graph");
        QVERIFY(bytes.size()<=8*1024*1024);ScopeGraph decoded;QVERIFY(decodeScopeGraph(bytes,&decoded));
        QCOMPARE(decoded.points.size(),100000);QCOMPARE(encodeScopeGraph(decoded),bytes);
        for(const auto &point:decoded.points)QCOMPARE(point.ownerId,owner);
        const auto index=compileScopeGraph(decoded);QVERIFY(index);
        const auto tail=index->resolve(ScopeType::Point,g.points.last().pointId);QVERIFY(tail);
        QVERIFY(tail->trustedAncestorIds[ScopeType::Equipment].contains(owner));
        QVERIFY(decoded.points.first().tombstone);QVERIFY(!decoded.points.last().tombstone);
        const auto wire=QJsonDocument::fromJson(bytes).object();QCOMPARE(wire["schemaVersion"],QJsonValue("3"));
        for(const auto bad:QJsonArray{0.5,-1,1,"0"}) {
            auto malformed=wire;auto points=wire["points"].toArray();auto first=points[0].toArray();first[1]=bad;points[0]=first;malformed["points"]=points;
            QVERIFY(!decodeScopeGraph(QJsonDocument(malformed).toJson(QJsonDocument::Compact),&decoded));
        }
        auto malformed=wire;auto owners=wire["owners"].toArray();owners.append(owners.first());malformed["owners"]=owners;
        QVERIFY(!decodeScopeGraph(QJsonDocument(malformed).toJson(QJsonDocument::Compact),&decoded));
        owners[1]=QJsonArray{"unassigned",""};malformed["owners"]=owners;
        QVERIFY(!decodeScopeGraph(QJsonDocument(malformed).toJson(QJsonDocument::Compact),&decoded));
    }
    void compactHundredThousandPointGraphKeepsOwnershipAndTombstones(){
        auto g=graph();for(int i=0;i<100000;++i)g.points.append({QString("p-%1").arg(i),PointOwnerType::Equipment,"device",i%2==0});
        const auto bytes=encodeScopeGraph(g);QVERIFY(!bytes.isEmpty());QVERIFY(bytes.size()<8*1024*1024);
        auto wire=QJsonDocument::fromJson(bytes).object();QCOMPARE(wire["schemaVersion"],QJsonValue("2"));
        ScopeGraph decoded;QVERIFY(decodeScopeGraph(bytes,&decoded));QCOMPARE(encodeScopeGraph(decoded),bytes);
        const auto index=compileScopeGraph(decoded);QVERIFY(index);const auto point=index->resolve(ScopeType::Point,u"p-99999");QVERIFY(point);QVERIFY(point->trustedAncestorIds[ScopeType::Equipment].contains("device"));
        auto points=wire["points"].toArray();auto first=points[0].toArray();first[3]="false";points[0]=first;wire["points"]=points;QVERIFY(!decodeScopeGraph(QJsonDocument(wire).toJson(),&decoded));
    }
    void explicitPolicyCannotBroadenExactOrWriteAuthorization() {
        const auto resource=resolveScopeGraphResource(graph(),ScopeType::Point,u"point"); QVERIFY(resource);
        auto role=grant(ScopeType::Area,"building",{"point.read","point.edit","control.request","history.export","control.read","screen.view","workspace.ops.enter"});
        AuthorizationEvaluator e;
        QVERIFY(!e.allowsRead(u"user",{role},u"point.read",*resource,now));
        role.scopeMatchPolicy=ScopeMatchPolicy::DescendantReadV1;
        QVERIFY(e.allowsRead(u"user",{role},u"point.read",*resource,now));
        QVERIFY(e.allowsRead(u"user",{role},u"workspace.ops.enter",*resource,now));
        QVERIFY(!e.allows(u"user",{role},u"point.read",*resource,now));
        for (auto action : {u"point.edit",u"control.request",u"history.export",u"control.read",u"screen.view"})
            QVERIFY(!e.allowsRead(u"user",{role},action,*resource,now));
        role.validUntil=now; QVERIFY(!e.allowsRead(u"user",{role},u"point.read",*resource,now));
        role.validUntil={}; role.enabled=false; QVERIFY(!e.allowsRead(u"user",{role},u"point.read",*resource,now));
    }
    void nestedAncestorsAreTrustedAndNotExactIdentities() {
        auto resource=resolveScopeGraphResource(graph(),ScopeType::Point,u"point"); QVERIFY(resource);
        QCOMPARE(resource->scopeIds.size(),1); QCOMPARE(resource->scopeIds.value(ScopeType::Point),QString("point"));
        QCOMPARE(resource->trustedAncestorIds.value(ScopeType::Area),QSet<QString>({"room","building"}));
        QVERIFY(resource->trustedAncestorIds.value(ScopeType::Equipment).contains("device"));
        QVERIFY(!resource->trustedAncestorIds.value(ScopeType::Equipment).contains("reference-device"));
        auto role=grant(ScopeType::Area,"building",{"point.read"}); role.scopeMatchPolicy=ScopeMatchPolicy::DescendantReadV1;
        AuthorizationEvaluator e; auto stale=*resource; stale.graphVersion=0; QVERIFY(!e.allowsRead(u"user",{role},u"point.read",stale,now));
        stale=*resource; stale.iamVersion=0; QVERIFY(!e.allowsRead(u"user",{role},u"point.read",stale,now));
        role.projectId="another-project"; QVERIFY(!e.allowsRead(u"user",{role},u"point.read",*resource,now));
    }
    void unknownUnassignedAndTombstoneStayDistinct() {
        const auto g=graph(); QVERIFY(!resolveScopeGraphResource(g,ScopeType::Point,u"unknown"));
        const auto unassigned=resolveScopeGraphResource(g,ScopeType::Point,u"unassigned"); QVERIFY(unassigned); QVERIFY(unassigned->trustedAncestorIds.isEmpty());
        const auto retired=resolveScopeGraphResource(g,ScopeType::Point,u"retired"); QVERIFY(retired);
        QVERIFY(!scopeGraphContains(g,ScopeType::Point,u"retired")); QVERIFY(scopeGraphContains(g,ScopeType::Point,u"retired",true));
        auto point=grant(ScopeType::Point,"unassigned",{"point.read"});
        QVERIFY(AuthorizationEvaluator{}.allows(u"user",{point},u"point.read",*unassigned,now));
    }
    void graphRejectsOrphansCyclesCrossStationAndOverflow() {
        auto g=graph(); g.areas[0].parentAreaId="room"; QVERIFY(!validateScopeGraph(g));
        g=graph(); g.areas[1].stationId="other-station"; QVERIFY(!validateScopeGraph(g));
        g=graph(); g.equipment[0].areaId="other-area"; QVERIFY(!validateScopeGraph(g));
        g=graph(); g.points[0].ownerId="missing"; QVERIFY(!validateScopeGraph(g));
        g=graph(); g.points.push_back(g.points[0]); QVERIFY(!validateScopeGraph(g));
        g=graph(); g.points[0].ownerType=PointOwnerType::Unassigned; QVERIFY(!validateScopeGraph(g));
        g=graph(); for(int n=0;n<7;++n)g.areas.push_back({QString("deep-%1").arg(n),"station",n?QString("deep-%1").arg(n-1):"room"}); QVERIFY(!validateScopeGraph(g));
    }
    void typedRoundTripRetainsVersionsAndRejectsUnknownFields() {
        const auto payload=encodeScopeGraph(graph()); QVERIFY(!payload.isEmpty()); ScopeGraph decoded; QString error;
        QVERIFY2(decodeScopeGraph(payload,&decoded,&error),qPrintable(error)); QCOMPARE(decoded.graphVersion,quint64(9007199254740993ULL));
        QCOMPARE(encodeScopeGraph(decoded),payload);
        auto object=QJsonDocument::fromJson(payload).object(); object["graphVersion"]=true; QVERIFY(!decodeScopeGraph(QJsonDocument(object).toJson(),&decoded));
        object=QJsonDocument::fromJson(payload).object(); object["approved"]=true; QVERIFY(!decodeScopeGraph(QJsonDocument(object).toJson(),&decoded));
        object=QJsonDocument::fromJson(payload).object(); object["graphVersion"]="01"; QVERIFY(!decodeScopeGraph(QJsonDocument(object).toJson(),&decoded));
        auto duplicate=payload; duplicate.insert(1,"\"projectId\":\"project\","); QVERIFY(!decodeScopeGraph(duplicate,&decoded));
        duplicate=payload; duplicate.insert(1,"\"projec\\u0074Id\":\"project\","); QVERIFY(!decodeScopeGraph(duplicate,&decoded));
    }
    void compiledIndexIsImmutableAndResolvesWithoutTheSourceModel() {
        auto source=graph(); auto compiled=compileScopeGraph(source); QVERIFY(compiled);
        source.points.clear(); source.areas.clear(); source.graphVersion=88;
        auto resolved=compiled->resolve(ScopeType::Point,u"point"); QVERIFY(resolved);
        QVERIFY(resolved->trustedAncestorIds.value(ScopeType::Area).contains("building"));
        QCOMPARE(compiled->stamp().graphVersion,quint64(9007199254740993ULL));
        QVERIFY(!compiled->contains(ScopeType::Point,u"retired")); QVERIFY(compiled->contains(ScopeType::Point,u"retired",true));
        QVERIFY(!compiled->resolve(ScopeType::Point,u"unknown"));
        auto invalid=graph();invalid.areas[0].parentAreaId="room"; QVERIFY(!compileScopeGraph(invalid));
    }
    void matchingPolicyValidationRejectsUnsupportedScopesAndNames() {
        ScopeMatchPolicy parsed; QVERIFY(parseScopeMatchPolicy(u"exact_v1",&parsed)); QCOMPARE(parsed,ScopeMatchPolicy::ExactV1);
        QVERIFY(!parseScopeMatchPolicy(u"descendant_write_v1",&parsed));
        SubjectRoleScopeBinding b; b.bindingId="binding";b.subjectId="user";b.roleId="role";b.projectId=b.scopeId="project";
        b.scopeMatchPolicy=ScopeMatchPolicy::DescendantReadV1; QVERIFY(!validateSubjectRoleScopeBinding(b));
        b.scopeType=ScopeType::Station;b.scopeId="station"; QVERIFY(validateSubjectRoleScopeBinding(b));
        b.scopeMatchPolicy=static_cast<ScopeMatchPolicy>(77); QVERIFY(!validateSubjectRoleScopeBinding(b));
    }
};
QTEST_APPLESS_MAIN(ScopeGraphTest)
#include "test_scope_graph.moc"
