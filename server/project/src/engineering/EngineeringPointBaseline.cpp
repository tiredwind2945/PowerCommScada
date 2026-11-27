#include "powercommscada/project/EngineeringPointBaseline.h"
#include <QJsonDocument>
#include <limits>

namespace powercommscada::project {
namespace {
QByteArray bytes(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
QJsonObject content(const EngineeringPointBaseline &r) { return {{"point",r.point},{"origin",r.origin}}; }
}
QByteArray engineeringBaselineSourceKey(const QJsonObject &origin) {
    return engineeringDigest({{"channel",origin["channelId"]},{"point",origin["sourcePointKey"]}});
}
bool validateEngineeringPointBaseline(const EngineeringPointBaseline &r) {
    if (!equipment::isEquipmentIdentifier(r.projectId) || !equipment::isEquipmentIdentifier(r.revisionId)
        || !equipment::isEquipmentIdentifier(r.pointId) || !r.rowVersion
        || r.rowVersion == std::numeric_limits<quint64>::max() || bytes(content(r)).size()>16384) return false;
    // Reuse the provenance field/type validator. References to actual directory
    // records are checked by the repository and the package catalog separately.
    const auto channel=r.origin["channelId"].toString();
    QJsonObject g{{"templateVersion",EngineeringTemplateVersion},
        {"channels",QJsonObject{{channel,QJsonObject{{"nodeId","unassigned"},{"protocolId",r.origin.contains("mmsType")?"iec61850":"iec104"},{"enabled",false},{"iec104Client",QJsonValue::Null}}}}},
        {"points",QJsonObject{{r.pointId,r.point}}},{"origins",QJsonObject{{r.pointId,r.origin}}},
        {"equipment",QJsonObject{}},{"screens",QJsonObject{}},{"screenKeys",QJsonObject{}},
        {"inputSha256",QString(64,'0')},{"revisionRowVersion","1"}};
    return validateEngineeringGenerated(r.projectId,u"forward",g,nullptr);
}
PackageParticipantDescriptor EngineeringPointBaselinePackageCodec::descriptor() {
    return {"project.engineeringPointBaselines","project",1,{"project.engineeringSetups"},
        {PackageCoverage::FullProject,PackageCoverage::FullBackup},53};
}
QByteArray EngineeringPointBaselinePackageCodec::encode(const EngineeringPointBaseline &r) {
    if(!validateEngineeringPointBaseline(r))return {};
    return bytes({{"schemaVersion",1},{"recordType","engineeringPointBaseline"},
        {"projectId",r.projectId},{"revisionId",r.revisionId},{"pointId",r.pointId},
        {"rowVersion",QString::number(r.rowVersion)},{"point",r.point},{"origin",r.origin},
        {"contentSha256",QString::fromLatin1(engineeringDigest(content(r)))}});
}
bool EngineeringPointBaselinePackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites,EngineeringPointBaseline *out,QString *error) {
    auto fail=[&]{if(error)*error="ENGINEERING_POINT_BASELINE_INVALID";return false;};
    if(!out||raw.isEmpty()||raw.size()>17408)return fail();
    const auto doc=QJsonDocument::fromJson(raw.toByteArray());const auto o=doc.object();
    const QStringList keys{"schemaVersion","recordType","projectId","revisionId","pointId","rowVersion","point","origin","contentSha256"};
    if(!doc.isObject()||o.size()!=keys.size())return fail();for(const auto &key:keys)if(!o.contains(key))return fail();
    bool ok=false;EngineeringPointBaseline r{o["projectId"].toString(),o["revisionId"].toString(),o["pointId"].toString(),
        o["rowVersion"].toString().toULongLong(&ok),o["point"].toObject(),o["origin"].toObject()};
    if(o["schemaVersion"]!=1||o["recordType"]!="engineeringPointBaseline"||!ok||QString::number(r.rowVersion)!=o["rowVersion"]
        ||!validateEngineeringPointBaseline(r)||o["contentSha256"]!=QString::fromLatin1(engineeringDigest(content(r))))return fail();
    if(mode!=ProjectPackageImportMode::BackupRestore) {
        if(mode==ProjectPackageImportMode::Clone) {
            r.projectId=rewrites.rewrite(u"project",r.projectId);r.revisionId=rewrites.rewrite(u"projectRevision",r.revisionId);
            r.pointId=rewrites.rewrite(u"logicalPoint",r.pointId);
            for(const auto &pair:{qMakePair("channelId",u"channel"),qMakePair("equipmentId",u"equipment"),qMakePair("stationId",u"station")}) {
                if(pair.first==QStringLiteral("equipmentId")&&r.origin.value("unassigned").toBool())continue;
                const auto value=rewrites.rewrite(pair.second,r.origin[pair.first].toString());if(value.isEmpty())return fail();r.origin[pair.first]=value;
            }
        }
        auto inputs=r.point["inputs"].toArray();
        for(int i=0;i<inputs.size();++i) {auto b=inputs[i].toObject();
            if(mode==ProjectPackageImportMode::Clone) {
                const auto id=rewrites.rewrite(u"sourceBinding",b["bindingId"].toString());
                const auto channel=rewrites.rewrite(u"channel",b["channelId"].toString());
                if(id.isEmpty()||channel.isEmpty())return fail();b["bindingId"]=id;b["channelId"]=channel;
            }
            b["enabled"]=false;inputs[i]=b;
        }
        r.point["inputs"]=inputs;r.rowVersion=1;
    }
    if(!validateEngineeringPointBaseline(r))return fail();*out=std::move(r);if(error)error->clear();return true;
}
}
