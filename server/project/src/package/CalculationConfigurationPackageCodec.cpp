#include "powercommscada/project/CalculationConfigurationPackageCodec.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSet>
#include <functional>
namespace powercommscada::project {
PackageParticipantDescriptor CalculationConfigurationPackageCodec::descriptor() {
    return {"project.calculationConfiguration","rules",1,{"project.revisions","project.logicalPoints","project.channels"},
        {PackageCoverage::FullProject,PackageCoverage::FullBackup},38};
}
QByteArray CalculationConfigurationPackageCodec::encode(const CalculationConfigurationRecord &record, PackageCoverage coverage) {
    if (coverage == PackageCoverage::SanitizedTemplate || !validateCalculationConfigurationRecord(record)) return {};
    return QJsonDocument(QJsonObject{{"recordType","calculationConfiguration"},{"schemaVersion",1},
        {"projectId",record.projectId},{"revisionId",record.revisionId},{"rowVersion",QString::number(record.rowVersion)},
        {"contentSha256",QString::fromLatin1(record.sha256.toHex())},
        {"configuration",QJsonDocument::fromJson(record.configurationJson).object()}}).toJson(QJsonDocument::Compact);
}
bool CalculationConfigurationPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites,CalculationConfigurationRecord *out,QString *error) {
    const auto fail=[&]{if(error)*error=QStringLiteral("计算配置备份类型、摘要、引用或版本无效");return false;};
    if (!out || bytes.isEmpty() || bytes.size()>MaximumCalculationConfigurationBytes+4096) return fail();
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return fail();
    const auto root=document.object();
    const QSet<QString> keys{"recordType","schemaVersion","projectId","revisionId","rowVersion","contentSha256","configuration"};
    if(root.size()!=keys.size()||root["recordType"]!="calculationConfiguration"||root["schemaVersion"]!=1||!root["configuration"].isObject())return fail();
    for(auto it=root.begin();it!=root.end();++it)if(!keys.contains(it.key()))return fail();
    bool ok=false;const auto version=root["rowVersion"].toString().toULongLong(&ok);
    if(!ok||!version||root["rowVersion"].toString()!=QString::number(version))return fail();
    CalculationConfiguration config;
    const auto payload=QJsonDocument(root["configuration"].toObject()).toJson(QJsonDocument::Compact);
    if(!decodeCalculationConfiguration(payload,&config,error))return false;
    CalculationConfigurationRecord record{root["projectId"].toString(),root["revisionId"].toString(),version,payload,
        QByteArray::fromHex(root["contentSha256"].toString().toLatin1())};
    if(!validateCalculationConfigurationRecord(record)||QString::fromLatin1(record.sha256.toHex())!=root["contentSha256"].toString())return fail();
    if(mode==ProjectPackageImportMode::Clone){
        const auto rewrite=[&](QStringView kind,QString &id){auto replacement=rewrites.rewrite(kind,id);if(!isCalculationIdentifier(replacement))return false;id=replacement;return true;};
        if(!rewrite(u"project",record.projectId)||!rewrite(u"projectRevision",record.revisionId))return fail();
        config.projectId=record.projectId;config.revisionId=record.revisionId;
        std::function<bool(QJsonObject &)> rewriteExpression=[&](QJsonObject &node){
            if(node["op"]=="ref") {auto id=node["pointId"].toString();if(!rewrite(u"logicalPoint",id))return false;node["pointId"]=id;}
            else if(node.contains("args")){auto args=node["args"].toArray();for(qsizetype i=0;i<args.size();++i){auto child=args[i].toObject();if(!rewriteExpression(child))return false;args[i]=child;}node["args"]=args;}return true;};
        for(auto &definition:config.definitions){
            if(!rewrite(u"logicalPoint",definition.pointId)||!rewriteExpression(definition.expression))return fail();
            for(auto &input:definition.inputs){if(!rewrite(u"logicalPoint",input.pointId)
                ||(!input.nodeId.isEmpty()&&!rewrite(u"forwardNode",input.nodeId)))return fail();}
        }
    }
    if(mode!=ProjectPackageImportMode::BackupRestore)record.rowVersion=1;
    // Import remains a pending project. This codec never installs a live engine.
    record.configurationJson=encodeCalculationConfiguration(config);
    record.sha256=QCryptographicHash::hash(record.configurationJson,QCryptographicHash::Sha256);
    if(!validateCalculationConfigurationRecord(record))return fail();
    *out=std::move(record);return true;
}
}
