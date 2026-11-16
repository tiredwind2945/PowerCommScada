#include "../../server/persistence/adapters/mysql/src/repositories/ScopeExpansionComparisonPrivate.h"
#include "powercommscada/identity/ScopeGraph.h"
#include <QCoreApplication>
#include <QRandomGenerator>
#include <cstdio>

using namespace powercommscada;
using namespace powercommscada::persistence::mysql::scope_expansion;
using identity::ScopeType;

static bool reference(const QVector<Grant> &grants, ScopeType type, QStringView id, bool metadata,
    const std::optional<identity::ResourceContext> &before,
    const std::optional<identity::ResourceContext> &after, QSet<QString> *permissions, QJsonArray *relations) {
    for (const auto &grant : grants) {
        if (metadata && grant.permission != u"equipment.read") continue;
        auto matches = [&](const auto &value) { return value &&
            (value->scopeIds.value(grant.type) == grant.id || value->trustedAncestorIds.value(grant.type).contains(grant.id)); };
        if (matches(after) && !matches(before)) {
            permissions->insert(grant.permission);
            relations->append(QJsonObject{{"subjectType",grant.subjectType},{"subjectId",grant.subjectId},
                {"bindingId",grant.bindingId},{"permission",grant.permission},
                {"resourceType",identity::scopeTypeName(type)},{"resourceId",id.toString()}});
        }
    }
    return true;
}
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"failed: %s:%d: %s\n",__FILE__,__LINE__,#x); return 1; } } while (false)
int main(int argc, char **argv) {
    QCoreApplication app(argc,argv);
    // Use the real resolver: retired points are deliberately present in both
    // graphs and remain resolvable, even when their ancestry changes.
    identity::ScopeGraph a,b;a.projectId=b.projectId="p";a.revisionId="r1";b.revisionId="r2";
    a.graphVersion=b.graphVersion=a.iamVersion=b.iamVersion=1;
    a.stations=b.stations={{"s1"},{"s2"}};
    a.areas={{"area","s1",{}}};b.areas={{"area","s2",{}}};
    a.equipment=b.equipment={{"dev","s1",{}}};
    for(int i=0;i<500;++i) {
        const auto id=QString("p%1").arg(i);
        a.points.append({id,identity::PointOwnerType::Area,"area",i%3==0});
        b.points.append({id,identity::PointOwnerType::Area,"area",i%4==0});
    }
    b.points.append({"new",identity::PointOwnerType::Station,"s2",false});
    auto before=identity::compileScopeGraph(a), after=identity::compileScopeGraph(b);
    CHECK(before && after);
    QVector<Grant> grants;
    QRandomGenerator random(34567);
    const QVector<ScopeType> types={ScopeType::Station,ScopeType::Area,ScopeType::Equipment,ScopeType::Point};
    const QStringList ids={"s1","s2","area","dev","p3","new","irrelevant"};
    for(int i=0;i<40;++i) grants.append({types[int(random.bounded(quint32(types.size())))],ids[int(random.bounded(quint32(ids.size())))],i%2?"point.read":"equipment.read","human_user",QString("user%1").arg(i),QString("binding%1").arg(i)});
    Comparator comparator(grants);QSet<QString> actualPermissions,expectedPermissions;QJsonArray actual,expected;
    for(const auto &point:b.points) {
        auto oldValue=before->resolve(ScopeType::Point,point.pointId),newValue=after->resolve(ScopeType::Point,point.pointId);
        CHECK(comparator.compare(ScopeType::Point,point.pointId,false,oldValue,newValue,&actualPermissions,&actual));
        reference(grants,ScopeType::Point,point.pointId,false,oldValue,newValue,&expectedPermissions,&expected);
    }
    for(auto type:{ScopeType::Station,ScopeType::Area,ScopeType::Equipment}) for(const auto &id:ids) {
        auto oldValue=before->resolve(type,id),newValue=after->resolve(type,id);
        CHECK(comparator.compare(type,id,true,oldValue,newValue,&actualPermissions,&actual));
        reference(grants,type,id,true,oldValue,newValue,&expectedPermissions,&expected);
    }
    CHECK(actual==expected && actualPermissions==expectedPermissions);
    // Large unchanged graph and matching ancestor must not consume the result budget.
    QVector<Grant> one={{ScopeType::Station,"s1","point.read","human_user","u","b"}};
    Comparator unchanged(one);identity::ResourceContext context;context.trustedAncestorIds[ScopeType::Station].insert("s1");
    QSet<QString> permissions;QJsonArray relations;
    for(int i=0;i<200000;++i) CHECK(unchanged.compare(ScopeType::Point,QString::number(i),false,context,context,&permissions,&relations));
    CHECK(relations.isEmpty());
    // At 10000 new edges succeed; 10001 fails closed without truncating a plan.
    Comparator limited(one);permissions.clear();relations=QJsonArray{};
    for(int i=0;i<10000;++i) CHECK(limited.compare(ScopeType::Point,QString::number(i),false,std::nullopt,context,&permissions,&relations));
    CHECK(relations.size()==10000);
    CHECK(!limited.compare(ScopeType::Point,u"overflow",false,std::nullopt,context,&permissions,&relations));
    CHECK(relations.size()==10000);
    std::puts("scope expansion comparison: passed");return 0;
}
