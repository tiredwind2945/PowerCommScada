#include "powercommscada/project/ForwardConfigurationImport.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <limits>

namespace powercommscada::project {
namespace {
bool fail(QString *error,const char *code) {if(error)*error=QString::fromLatin1(code);return false;}
bool mapNode(QString *node,const QHash<QString,QString> &map) {
    if(node->isEmpty()||*node==u"unassigned")return true;
    const auto found=map.constFind(*node);
    if(found==map.cend()||!equipment::isEquipmentIdentifier(*found)||*found==u"unassigned")return false;
    *node=*found;return true;
}
bool mapField(QJsonObject &object,const char *name,const QHash<QString,QString> &map) {
    if(!object.contains(name))return true;
    if(!object.value(name).isString())return false;
    auto node=object.value(name).toString();if(!mapNode(&node,map))return false;
    object[name]=node;return true;
}
// Scene bindings (including status bindings) and auxiliary forwarding targets
// use the same nodeId field. Original engineering files never enter this walk.
QJsonValue visitNodeFields(QJsonValue value, const std::function<void(QString &)> &visit) {
    if (value.isArray()) {
        auto array = value.toArray();
        for (qsizetype i = 0; i < array.size(); ++i) array[i] = visitNodeFields(array[i], visit);
        return array;
    }
    if (!value.isObject()) return value;
    auto object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (it.key() == u"nodeId" && it.value().isString()) {
            auto id = it.value().toString();
            visit(id);
            it.value() = id;
        } else if (it.value().isArray() || it.value().isObject()) {
            it.value() = visitNodeFields(it.value(), visit);
        }
    }
    return object;
}

bool updateAuxiliaryReferences(AuxiliaryBackupConfiguration &aux, QJsonObject &setup,
    const QString &projectId, const QString &revisionId, const std::function<void(QString &)> &visit) {
    const auto scene = [&](QJsonObject object) {
        object["projectId"] = projectId;
        if (object.contains("elements")) object["elements"] = visitNodeFields(object["elements"], visit);
        return object;
    };
    auto generated = setup.value("generated").toObject();
    if (generated.contains("screens")) {
        auto screens = generated["screens"].toObject();
        for (auto it = screens.begin(); it != screens.end(); ++it) it.value() = scene(it.value().toObject());
        generated["screens"] = screens;
        setup["generated"] = generated;
    }
    if (setup.contains("auxiliaryDraft")) {
        auto draft = setup["auxiliaryDraft"].toObject();
        draft["forwardingTargets"] = visitNodeFields(draft["forwardingTargets"], visit);
        setup["auxiliaryDraft"] = draft;
    }
    for (auto &screen : aux.screens) {
        screen.projectId = projectId;
        screen.revisionId = revisionId;
        screen.rowVersion = 1;
        screen.sceneJson = QJsonDocument(scene(QJsonDocument::fromJson(screen.sceneJson).object())).toJson(QJsonDocument::Compact);
    }
    for (auto &record : aux.alarms) {
        record.rule.projectId = projectId;
        record.rule.configRevision = revisionId;
        record.rowVersion = 1;
        visit(record.rule.nodeId);
    }
    if (aux.controls) {
        auto &set = *aux.controls;
        set.projectId = projectId;
        set.revisionId = revisionId;
        set.rowVersion = set.revisionRowVersion = 1;
        for (auto &target : set.targets) {
            target.configRevision = revisionId;
            visit(target.nodeId);
            for (auto &permit : target.permissives) visit(permit.nodeId);
        }
        for (auto &entry : set.scenes) if (entry.trigger) visit(entry.trigger->nodeId);
    }
    if (aux.calculations) {
        auto &record = *aux.calculations;
        CalculationConfiguration config;
        if (!decodeCalculationConfiguration(record.configurationJson, &config)) return false;
        config.projectId = record.projectId = projectId;
        config.revisionId = record.revisionId = revisionId;
        for (auto &definition : config.definitions)
            for (auto &input : definition.inputs) visit(input.nodeId);
        record.rowVersion = 1;
        record.configurationJson = encodeCalculationConfiguration(config);
        record.sha256 = QCryptographicHash::hash(record.configurationJson, QCryptographicHash::Sha256);
        const auto previews = rules::Calculations::evaluate(config, {}, 0, {});
        for (auto &entry : aux.alarms) {
            if (!entry.rule.calculation) continue;
            const auto found = previews.constFind(entry.rule.pointId);
            if (found == previews.cend()) return false;
            entry.rule.calculation->definitionSha256 = found->definitionSha256;
        }
    }
    return true;
}
}
QSet<QString> auxiliaryConfigurationNodes(const ForwardBackupInventory &inventory) {
    QSet<QString> result;
    if (!inventory.auxiliary) return result;
    const auto &aux = *inventory.auxiliary;
    auto add = [&](const QString &id) { if (!id.isEmpty() && id != u"unassigned") result.insert(id); };
    auto addScene = [&](const QJsonObject &scene) {
        for (const auto &binding : screens::screenPointReferences(scene)) add(binding.nodeId);
    };
    auto setup = QJsonDocument::fromJson(inventory.setup.setupJson).object();
    for (const auto &target : setup.value("auxiliaryDraft").toObject().value("forwardingTargets").toArray())
        add(target.toObject().value("nodeId").toString());
    const auto generated = setup.value("generated").toObject().value("screens").toObject();
    for (const auto &scene : generated) addScene(scene.toObject());
    for (const auto &screen : aux.screens) addScene(QJsonDocument::fromJson(screen.sceneJson).object());
    for (const auto &entry : aux.alarms) add(entry.rule.nodeId);
    if (aux.controls) {
        for (const auto &target : aux.controls->targets) {
            add(target.nodeId);
            for (const auto &permit : target.permissives) add(permit.nodeId);
        }
        for (const auto &scene : aux.controls->scenes) if (scene.trigger) add(scene.trigger->nodeId);
    }
    if (aux.calculations) {
        CalculationConfiguration config;
        if (decodeCalculationConfiguration(aux.calculations->configurationJson, &config))
            for (const auto &definition : config.definitions)
                for (const auto &input : definition.inputs) add(input.nodeId);
    }
    return result;
}
QString forwardImportUnresolvedNodeKey(QStringView channelId) {
    if(!equipment::isEquipmentIdentifier(channelId))return {};
    return QStringLiteral("source-")+QString::fromLatin1(QCryptographicHash::hash(channelId.toString().toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}
QByteArray forwardImportRequestSha256(const EngineeringInputState &target,QByteArrayView zipSha256,
    const QHash<QString,QString> &nodeMap, bool auxiliary) {
    const auto hex=zipSha256.toByteArray();
    if(hex.size()!=64||QByteArray::fromHex(hex).toHex()!=hex||!validateProject(target.project))return {};
    const bool projectOnly=auxiliary&&target.revision.revisionId.isEmpty();
    if(projectOnly ? (target.revision.rowVersion!=0||target.setup.rowVersion!=0)
        : (!validateProjectRevision(target.revision)||target.revision.projectId!=target.project.projectId
           ||target.setup.projectId!=target.project.projectId||target.setup.revisionId!=target.revision.revisionId
           ||(!auxiliary&&!target.setup.rowVersion)))return {};
    QJsonObject nodes;
    for(auto it=nodeMap.cbegin();it!=nodeMap.cend();++it){
        if(!equipment::isEquipmentIdentifier(it.key())||!equipment::isEquipmentIdentifier(it.value()))return {};
        nodes.insert(it.key(),it.value());
    }
    auto binding=QJsonObject{{"schemaVersion",1},{"projectId",target.project.projectId},{"revisionId",target.revision.revisionId},
        {"projectRowVersion",QString::number(target.project.rowVersion)},{"revisionRowVersion",QString::number(target.revision.rowVersion)},
        {"setupRowVersion",QString::number(target.setup.rowVersion)},{"zipSha256",QString::fromLatin1(hex)},{"nodeMap",nodes}};
    if (auxiliary) binding["operation"]="auxiliaryProjectRestore";
    return QCryptographicHash::hash(QJsonDocument(binding).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
bool prepareForwardConfigurationImport(const ForwardBackupInventory &source,
    const Project &targetProject,const ProjectRevision &targetRevision,quint64 targetSetupVersionAfterCommit,
    const QHash<QString,QString> &nodeMap,ForwardBackupInventory *out,QString *error)
{
    if(error)error->clear();if(!out||out==&source)return fail(error,"FORWARD_IMPORT_OUTPUT_REQUIRED");*out={};
    if(!validateForwardBackupInventory(source,error))return false;
    if(!validateProject(targetProject)||!validateProjectRevision(targetRevision)
        ||targetRevision.projectId!=targetProject.projectId||targetRevision.status!=ProjectRevisionStatus::Draft
        ||(!source.auxiliary && !targetProject.activeRevisionId.isEmpty())||targetProject.status==ProjectStatus::Disabled
        ||targetRevision.rowVersion==std::numeric_limits<quint64>::max()||!targetSetupVersionAfterCommit)
        return fail(error,"FORWARD_IMPORT_TARGET_INVALID");
    auto result=source;result.project=targetProject;result.revision=targetRevision;
    result.revision.rowVersion=targetRevision.rowVersion+1;
    result.revision.forwardRuntimeModelJson.clear();result.revision.forwardRuntimeModelSha256.clear();result.revision.forwardRuntimeSourceRowVersion=0;
    result.setup.projectId=targetProject.projectId;result.setup.revisionId=targetRevision.revisionId;result.setup.rowVersion=targetSetupVersionAfterCommit;
    QJsonObject setup;if(!decodeEngineeringSetup(source.setup.setupJson,&setup,error))return false;
    const auto previousGenerated=setup.value("generated").toObject();
    bool inputWasCurrent=!previousGenerated.isEmpty()
        &&previousGenerated.value("inputSha256").toString().toLatin1()==engineeringDigest(engineeringEditableSetup(setup));
    bool structureWasCurrent=previousGenerated.contains("structureInputSha256")
        &&previousGenerated.value("structureInputSha256").toString().toLatin1()==engineeringStructureDigest(setup);
    bool remappedNode=false;
    for(auto it=nodeMap.cbegin();it!=nodeMap.cend();++it)remappedNode|=it.key()!=it.value();
    bool hasOriginalFiles=false;
    for(const auto &sourceEntry:setup.value("sources").toArray())
        hasOriginalFiles|=!sourceEntry.toObject().value("files").toArray().isEmpty();
    // Source files may themselves contain node identifiers. Preserve their bytes
    // and force a fresh check when a node changes instead of blessing a stale plan.
    if(remappedNode&&hasOriginalFiles){inputWasCurrent=false;structureWasCurrent=false;}
    setup["projectId"]=targetProject.projectId;
    QHash<QString,QString> sourceChannelNodes;
    for(const auto &channel:source.channels)sourceChannelNodes.insert(channel.channelId,channel.nodeId);
    auto sources=setup.value("sources").toArray();
    for(qsizetype i=0;i<sources.size();++i) {
        auto item=sources[i].toObject();
        // An empty source node lets the planner read node IDs from original
        // files. Pin the imported channel's resolved target so a later check
        // cannot silently restore an old ID embedded in those files.
        if(item.value("nodeId").toString().isEmpty()){
            const auto original=sourceChannelNodes.value(item.value("channelId").toString());
            if(!original.isEmpty()&&original!=u"unassigned")item["nodeId"]=original;
            else if(!item.value("files").toArray().isEmpty()){
                auto key=forwardImportUnresolvedNodeKey(item.value("channelId").toString());
                if(key.isEmpty()||!mapNode(&key,nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");
                item["nodeId"]=key;
                // The value is already a target node, not another source key.
                auto files=item.value("files").toArray();
                for(qsizetype j=0;j<files.size();++j){auto file=files[j].toObject();auto defaults=file.value("defaults").toObject();
                    if(!mapField(defaults,"nodeId",nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");
                    file["defaults"]=defaults;files[j]=file;}
                item["files"]=files;sources[i]=item;continue;
            }
        }
        if(!mapField(item,"nodeId",nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");
        auto files=item.value("files").toArray();
        for(qsizetype j=0;j<files.size();++j){auto file=files[j].toObject();auto defaults=file.value("defaults").toObject();
            if(!mapField(defaults,"nodeId",nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");
            file["defaults"]=defaults;files[j]=file;}
        item["files"]=files;sources[i]=item;
    }
    setup["sources"]=sources;
    if (result.auxiliary) {
        bool mapped = true;
        if (!updateAuxiliaryReferences(*result.auxiliary, setup, targetProject.projectId, targetRevision.revisionId,
            [&](QString &id) { if (!mapNode(&id, nodeMap)) mapped = false; }) || !mapped)
            return fail(error, "AUXILIARY_IMPORT_REFERENCE_INVALID");
    }
    auto generated=setup.value("generated").toObject();
    if(!generated.isEmpty()) {
        if(!source.auxiliary && (!generated.value("screens").toObject().isEmpty()||!generated.value("screenKeys").toObject().isEmpty()))
            return fail(error,"FORWARD_IMPORT_UNSUPPORTED_SCREEN");
        auto channels=generated.value("channels").toObject();
        for(auto it=channels.begin();it!=channels.end();++it){auto channel=it.value().toObject();
            if(!mapField(channel,"nodeId",nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");it.value()=channel;}
        generated["channels"]=channels;
        const bool revisionWasCurrent=!(remappedNode&&hasOriginalFiles)
            &&previousGenerated.value("revisionRowVersion").toString()==QString::number(source.revision.rowVersion);
        generated["revisionRowVersion"]=QString::number(revisionWasCurrent?result.revision.rowVersion:quint64(1));
        const auto inputDigest=engineeringDigest(engineeringEditableSetup(setup));
        generated["inputSha256"]=inputWasCurrent?QString::fromLatin1(inputDigest)
            :QString(64,inputDigest==QByteArray(64,'0')?QChar('1'):QChar('0'));
        if(generated.contains("structureInputSha256")) {
            const auto structureDigest=engineeringStructureDigest(setup);
            generated["structureInputSha256"]=structureWasCurrent?QString::fromLatin1(structureDigest)
                :QString(64,structureDigest==QByteArray(64,'0')?QChar('1'):QChar('0'));
        }
        setup["generated"]=generated;
    }
    result.setup.setupJson=QJsonDocument(setup).toJson(QJsonDocument::Compact);
    for(auto &channel:result.channels){channel.projectId=targetProject.projectId;channel.revisionId=targetRevision.revisionId;channel.rowVersion=1;
        if(!mapNode(&channel.nodeId,nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");}
    for(auto &point:result.points){point.projectId=targetProject.projectId;point.revisionId=targetRevision.revisionId;point.rowVersion=1;}
    for(auto &baseline:result.baselines){baseline.projectId=targetProject.projectId;baseline.revisionId=targetRevision.revisionId;baseline.rowVersion=1;}
    if(result.forwarding){ForwardingConfiguration config;
        if(!decodeForwardingConfiguration(result.forwarding->configurationJson,&config))return fail(error,"FORWARD_IMPORT_FORWARDING_INVALID");
        config.projectId=targetProject.projectId;
        config.controlPoints.clear();config.controlMappings.clear();config.acquisitionControlModes={};
        for(auto &destination:config.destinations)if(!mapNode(&destination.nodeId,nodeMap))return fail(error,"FORWARD_IMPORT_NODE_MAPPING_MISSING");
        result.forwarding->projectId=targetProject.projectId;result.forwarding->revisionId=targetRevision.revisionId;result.forwarding->rowVersion=1;
        result.forwarding->configurationJson=encodeForwardingConfiguration(config);
        result.forwarding->sha256=QCryptographicHash::hash(result.forwarding->configurationJson,QCryptographicHash::Sha256);
    }
    if(result.directory){equipment::EquipmentDirectory directory;
        if(!equipment::decodeEquipmentDirectory(result.directory->directoryJson,&directory))return fail(error,"FORWARD_IMPORT_DIRECTORY_INVALID");
        directory.projectId=targetProject.projectId;result.directory->projectId=targetProject.projectId;result.directory->revisionId=targetRevision.revisionId;
        result.directory->rowVersion=1;result.directory->directoryJson=equipment::encodeEquipmentDirectory(directory);
        result.directory->sha256=QCryptographicHash::hash(result.directory->directoryJson,QCryptographicHash::Sha256);
    }
    if(result.assignments){result.assignments->projectId=targetProject.projectId;result.assignments->revisionId=targetRevision.revisionId;
        result.assignments->rowVersion=1;for(auto &row:result.assignments->assignments)row.rowVersion=1;}
    if(!validateForwardBackupInventory(result,error))return false;*out=std::move(result);return true;
}
} // namespace powercommscada::project
