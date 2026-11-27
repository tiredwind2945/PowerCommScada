#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/integration/forward/ConfigPublication.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QMutex>
#include <QMutexLocker>
#include <QTimeZone>
#include <cmath>
#include <functional>
#include <powercomm/forwardwire/DerivedPoint.h>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>
#include <powercomm/app/runtime/projectruntime.h>
#include <powercomm/iec104/iec104server.h>
#endif

namespace powercommscada::integration::forward_ {
namespace {
// Framework owns the native codec but does not implement this product profile.
// Normalization is only for Framework validation; the persisted model retains
// the explicit profile and must have a matching extension.
QSet<QString> normalizeEv8000Channels(QJsonObject *model)
{
    QSet<QString> ids;auto channels=model->value("channels").toArray();
    for(qsizetype i=0;i<channels.size();++i){auto channel=channels[i].toObject();auto config=channel.value("config").toObject();
        if(config.value("payloadProfileId")!=QJsonValue("ev8000.point.v1"))continue;
        ids.insert(channel.value("id").toString());config["payloadProfileId"]="powercomm.point.v1";channel["config"]=config;channels[i]=channel;
    }
    (*model)["channels"]=channels;return ids;
}
void restoreEv8000Channels(QJsonObject *model,const QSet<QString> &ids)
{
    auto channels=model->value("channels").toArray();for(qsizetype i=0;i<channels.size();++i){auto channel=channels[i].toObject();if(!ids.contains(channel.value("id").toString()))continue;auto config=channel.value("config").toObject();config["payloadProfileId"]="ev8000.point.v1";channel["config"]=config;channels[i]=channel;}(*model)["channels"]=channels;
}
// Only pure projections of exact model bytes are retained. No SQL handles,
// authorization or project-active evidence enters this content-addressed cache.
struct InputBindingProjectionCache {
    struct Entry { QHash<QString,PublishedInputBinding> bindings; quint64 charge=0; };
    static constexpr quint64 MaximumEntries=16, MaximumChargedBytes=32*1024*1024;
    QMutex mutex;
    QHash<QByteArray,Entry> entries;
    QList<QByteArray> order;
    InputBindingProjectionCacheMetrics metrics;
    bool find(const QByteArray &key,QHash<QString,PublishedInputBinding> *output) {
        QMutexLocker lock(&mutex);const auto found=entries.constFind(key);
        if(found==entries.cend()){++metrics.misses;return false;}
        *output=found->bindings;order.removeAll(key);order.append(key);++metrics.hits;return true;
    }
    void insert(const QByteArray &key,qsizetype bytes,const QHash<QString,PublishedInputBinding> &bindings) {
        if(bindings.isEmpty())return; // source-less models require current full validation
        const auto charge=quint64(bytes)*2+quint64(bindings.size())*256;
        if(charge>MaximumChargedBytes)return;
        QMutexLocker lock(&mutex);if(entries.contains(key))return;
        while(!order.isEmpty()&&(entries.size()>=qsizetype(MaximumEntries)||metrics.chargedBytes+charge>MaximumChargedBytes)){
            const auto oldest=order.takeFirst();metrics.chargedBytes-=entries.value(oldest).charge;
            entries.remove(oldest);++metrics.evictions;
        }
        entries.insert(key,{bindings,charge});order.append(key);metrics.chargedBytes+=charge;metrics.entries=entries.size();
    }
};
InputBindingProjectionCache &inputBindingCache(){static InputBindingProjectionCache cache;return cache;}
struct CatalogProjectionCache {
    struct Entry { RuntimeCatalogModelMetadata metadata; quint64 charge=0; };
    static constexpr quint64 MaximumEntries=16, MaximumChargedBytes=32*1024*1024;
    QMutex mutex;
    QHash<QByteArray,Entry> entries;
    QList<QByteArray> order;
    RuntimeModelProjectionCacheMetrics metrics;
    bool find(const QByteArray &key,RuntimeCatalogModelMetadata *output) {
        QMutexLocker lock(&mutex);const auto found=entries.constFind(key);
        if(found==entries.cend()){++metrics.misses;return false;}
        *output=found->metadata;order.removeAll(key);order.append(key);++metrics.hits;return true;
    }
    void insert(const QByteArray &key,qsizetype bytes,const RuntimeCatalogModelMetadata &metadata) {
        quint64 charge=quint64(bytes)*2+quint64(metadata.points.size())*sizeof(RuntimeCatalogPointMetadata)
            +quint64(metadata.channels.size())*sizeof(RuntimeCatalogChannelMetadata);
        for(const auto &point:metadata.points)charge+=quint64(point.inputs.size())*sizeof(RuntimeCatalogBindingMetadata);
        if(charge>MaximumChargedBytes)return;
        QMutexLocker lock(&mutex);if(entries.contains(key))return;
        while(!order.isEmpty()&&(entries.size()>=qsizetype(MaximumEntries)||metrics.chargedBytes+charge>MaximumChargedBytes)){
            const auto oldest=order.takeFirst();metrics.chargedBytes-=entries.value(oldest).charge;
            entries.remove(oldest);++metrics.evictions;
        }
        entries.insert(key,{metadata,charge});order.append(key);metrics.chargedBytes+=charge;metrics.entries=entries.size();
    }
};
CatalogProjectionCache &catalogProjectionCache(){static CatalogProjectionCache cache;return cache;}
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
bool safeXml(const QByteArray &bytes)
{
    QXmlStreamReader xml(bytes);
    int depth=0, nodes=0;
    QStringList stack;
    QHash<QString,QStringList> edges;
    QHash<QString,qint64> weights, textBytes, instances;
    QString current;
    while (!xml.atEnd()) {
        const auto token=xml.readNext();
        if (token==QXmlStreamReader::DTD || token==QXmlStreamReader::EntityReference) return false;
        if (++nodes>100000) return false;
        if (xml.isStartElement()) {
            if (++depth>64) return false;
            const auto name=xml.name().toString();
            const auto attrs=xml.attributes();
            qint64 size=name.toUtf8().size();
            for (const auto &attr:attrs) {
                if (attr.value().size()>2048) return false;
                size+=attr.name().toUtf8().size()+attr.value().toUtf8().size();
            }
            if (depth==1 && (name!="SCL" || (!xml.namespaceUri().isEmpty()
                && xml.namespaceUri()!="http://www.iec.ch/61850/2003/SCL"))) return false;
            if ((name=="DO" || name=="SDO" || name=="DA" || name=="BDA") && attrs.hasAttribute("count")) return false;
            if (name=="LN" || name=="LN0") {
                const auto type=attrs.value("lnType").toString();
                if (type.isEmpty()) return false;
                ++instances["LNodeType:"+type];
            }
            if (!stack.isEmpty() && stack.last()=="DataTypeTemplates") {
                if (!current.isEmpty() || !attrs.hasAttribute("id")) return false;
                current=name+":"+attrs.value("id").toString();
                if (weights.contains(current)) return false;
                weights.insert(current,1);textBytes.insert(current,size);
            } else if (!current.isEmpty()) {
                ++weights[current];textBytes[current]+=size;
                QString target;
                if (name=="DO" || name=="SDO") target="DOType:"+attrs.value("type").toString();
                if ((name=="DA" || name=="BDA") && attrs.value("bType")=="Struct") target="DAType:"+attrs.value("type").toString();
                if (!target.isEmpty()) edges[current].append(target);
            }
            stack.append(name);
        } else if (xml.isCharacters() && !current.isEmpty()) {
            textBytes[current]+=xml.text().toUtf8().size();
        } else if (xml.isEndElement()) {
            if (stack.isEmpty()) return false;
            stack.removeLast();
            if (!stack.isEmpty() && stack.last()=="DataTypeTemplates") current.clear();
            --depth;
        }
    }
    if (xml.hasError() || depth) return false;
    struct Expansion { qint64 nodes=0,bytes=0;int height=0; };
    QSet<QString> active;
    QHash<QString,Expansion> expanded;
    std::function<bool(const QString&,int)> visit=[&](const QString &id,int depth)->bool {
        if (depth>32 || active.contains(id) || !weights.contains(id)) return false;
        if (expanded.contains(id)) return depth+expanded.value(id).height<=32;
        active.insert(id);
        Expansion value{weights.value(id),textBytes.value(id),0};
        for (const auto &child:edges.value(id)) {
            if (!visit(child,depth+1)) return false;
            const auto more=expanded.value(child);
            value.nodes+=more.nodes;value.bytes+=more.bytes;
            value.height=qMax(value.height,more.height+1);
            if (value.nodes>10000 || value.bytes>16*1024*1024 || value.height>32) return false;
        }
        active.remove(id);expanded.insert(id,value);return true;
    };
    qint64 total=0, strings=0;
    for (auto it=weights.cbegin();it!=weights.cend();++it) {
        if (!visit(it.key(),0)) return false;
        const auto value=expanded.value(it.key());
        if ((total+=value.nodes)>100000 || (strings+=value.bytes)>16*1024*1024) return false;
    }
    total=0;strings=0;
    for (auto it=instances.cbegin();it!=instances.cend();++it) {
        if (!visit(it.key(),0)) return false;
        const auto value=expanded.value(it.key());
        if ((total+=value.nodes*it.value())>100000 || (strings+=value.bytes*it.value())>16*1024*1024) return false;
    }
    return true;
}

bool onlyKnownFields(const QJsonValue &provided,const QJsonValue &canonical)
{
    if (provided.isObject()) {
        if (!canonical.isObject()) return false;
        const auto input=provided.toObject(),allowed=canonical.toObject();
        for(auto it=input.constBegin();it!=input.constEnd();++it)
            if(!allowed.contains(it.key()) || !onlyKnownFields(it.value(),allowed.value(it.key()))) return false;
    } else if(provided.isArray()) {
        if(!canonical.isArray() || provided.toArray().size()!=canonical.toArray().size()) return false;
        const auto input=provided.toArray(),allowed=canonical.toArray();
        for(qsizetype i=0;i<input.size();++i)if(!onlyKnownFields(input.at(i),allowed.at(i)))return false;
    }
    return true;
}
bool resolve(const QJsonObject &model, QTemporaryDir *directory, PowerComm::App::ResolvedProjectResources *resources)
{
    if (!model.contains("iec61850Resources")) return true;
    const auto input=model.value("iec61850Resources");
    if (!input.isArray() || input.toArray().size()>4 || !directory->isValid()) return false;
    QSet<QString> ids;
    qint64 total=0;
    static const QRegularExpression hash("^[a-f0-9]{64}$");
    static const QRegularExpression name("^[^/\\\\]{1,240}\\.(scd|icd|cid|scl)$",QRegularExpression::CaseInsensitiveOption);
    for (const auto &entry:input.toArray()) {
        if (!entry.isObject()) return false;
        const auto item=entry.toObject();
        if (item.size()!=4 || !item.value("id").isString() || !item.value("sha256").isString()
            || !item.value("fileName").isString() || !item.value("contentBase64").isString()) return false;
        const auto id=item.value("id").toString();
        if (!hash.match(id).hasMatch() || ids.contains(id) || item.value("sha256")!=id
            || !name.match(item.value("fileName").toString()).hasMatch()) return false;
        const auto encoded=item.value("contentBase64").toString().toLatin1();
        if (encoded.isEmpty() || encoded.size()>2796204) return false;
        const auto bytes=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
        if (bytes.isEmpty() || bytes.size()>2097152 || bytes.toBase64()!=encoded
            || (total+=bytes.size())>4194304 || QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=id.toLatin1()
            || !safeXml(bytes)) return false;
        ids.insert(id);
        const auto path=directory->filePath(id+".scd");
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
            || file.write(bytes)!=bytes.size()) return false;
        file.close();
        resources->resources.append({id,path,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256),bytes.size()});
    }
    return true;
}
#endif
}
bool FrameworkAppRuntimeModelValidator::available() const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    return true;
#else
    return false;
#endif
}
RuntimeModelValidation FrameworkAppRuntimeModelValidator::validate(QByteArrayView modelJson) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (modelJson.isEmpty() || modelJson.size()>ForwardConfigCodec::MaximumModelBytes) return {false,"MODEL_SIZE_INVALID"};
    const auto bytes=modelJson.toByteArray();
    const auto document=QJsonDocument::fromJson(bytes);
    if (document.toJson(QJsonDocument::Compact)!=bytes) return {false,"FRAMEWORK_MODEL_NOT_CANONICAL"};
    const auto originalObject=document.object();
    auto nativeObject=originalObject;
    const auto engineering=nativeObject.take("scadaMmsAcquisitionV1");
    if(!engineering.isUndefined() && (engineering!=QJsonValue(true)||!originalObject.contains("iec61850Resources")))
        return {false,"MMS_ENGINEERING_MODEL_INVALID"};
    const auto extension=nativeObject.take("scadaDerivedInputs");
    const auto evExtension=nativeObject.take("ev8000Outputs");
    if(!extension.isUndefined()&&!PowerComm::ForwardWire::derivedModelEnvelope(extension))return {false,"MODEL_DERIVED_EXTENSION_INVALID"};
    const auto evIds=normalizeEv8000Channels(&nativeObject);
    const auto decoded=PowerComm::App::ProjectModelJsonCodec::decode(QJsonDocument(nativeObject).toJson(QJsonDocument::Compact));
    if (!decoded || (decoded.value().schemaVersion!=6 && decoded.value().schemaVersion!=7)) return {false,"FRAMEWORK_MODEL_DECODE_FAILED"};
    const auto canonical=PowerComm::App::ProjectModelJsonCodec::encode(decoded.value());
    auto object=nativeObject;
    object.remove("iec61850Resources");
    if (!canonical || canonical.value()!=QJsonDocument(object).toJson(QJsonDocument::Compact)) return {false,"FRAMEWORK_MODEL_NOT_CANONICAL"};
    if(evExtension.isUndefined()&&!evIds.isEmpty())return {false,"MODEL_EV8000_EXTENSION_INVALID"};
    if(!evExtension.isUndefined()){
        using namespace PowerComm::App;
        const auto object=evExtension.toObject();
        if(!evExtension.isObject()||object.size()!=2||object.value("schemaVersion")!=QJsonValue(1)||!object.value("channels").isArray()||object.value("channels").toArray().isEmpty()||object.value("channels").toArray().size()>128)return {false,"MODEL_EV8000_EXTENSION_INVALID"};
        QSet<QString> seenChannels,seenBindings;
        const auto validInt=[](const QJsonValue&v){return v.isDouble()&&std::isfinite(v.toDouble())&&v.toDouble()==std::floor(v.toDouble())&&v.toDouble()>=0&&v.toDouble()<=65535;};
        for(const auto &item:object.value("channels").toArray()){
            if(!item.isObject())return {false,"MODEL_EV8000_EXTENSION_INVALID"};
            const auto channel=item.toObject();const auto id=channel.value("channelId").toString();
            if(channel.size()!=6||id.isEmpty()||seenChannels.contains(id)||channel.value("profile")!=QJsonValue("ev8000.point.v1")||!validInt(channel.value("stationId"))||!QTimeZone::isTimeZoneIdAvailable(channel.value("timestampZone").toString().toUtf8())||(channel.value("missingSourceTime")!=QJsonValue("reject")&&channel.value("missingSourceTime")!=QJsonValue("sendTime"))||!channel.value("mappings").isArray()||channel.value("mappings").toArray().isEmpty()||channel.value("mappings").toArray().size()>200000)return {false,"MODEL_EV8000_EXTENSION_INVALID"};
            if(!evIds.contains(id))return {false,"MODEL_EV8000_EXTENSION_INVALID"};
            seenChannels.insert(id);const ChannelDefinition *native=nullptr;for(const auto &candidate:decoded.value().channels)if(candidate.id.value==id)native=&candidate;
            const auto *udp=native?std::get_if<UdpSenderConfig>(&native->config):nullptr;
            if(!native||!native->enabled||native->protocol!=ProtocolKind::Udp||native->role!=ChannelRole::Sender||!udp||udp->payloadProfileId!=u"powercomm.point.v1"||udp->ackMode!=UdpAckMode::None||native->qualityLossPolicy!=QualityLossPolicy::AllowWithDiagnostic)return {false,"MODEL_EV8000_EXTENSION_INVALID"};
            QSet<int> indexes;QSet<QString> channelBindings;
            for(const auto &entry:channel.value("mappings").toArray()){
                if(!entry.isObject())return {false,"MODEL_EV8000_EXTENSION_INVALID"};const auto m=entry.toObject();const auto bindingId=m.value("bindingId").toString();
                if(m.size()!=2||bindingId.isEmpty()||seenBindings.contains(bindingId)||!validInt(m.value("monitorIndex"))||indexes.contains(m.value("monitorIndex").toInt()))return {false,"MODEL_EV8000_EXTENSION_INVALID"};
                indexes.insert(m.value("monitorIndex").toInt());seenBindings.insert(bindingId);channelBindings.insert(bindingId);
                const PointBinding *binding=nullptr;for(const auto &candidate:decoded.value().bindings)if(candidate.id.value==bindingId)binding=&candidate;
                if(!binding||!binding->enabled||binding->channelId.value!=id||binding->mode!=BindingMode::DataOutput||!std::holds_alternative<UdpPointAddress>(binding->address))return {false,"MODEL_EV8000_EXTENSION_INVALID"};
                const PointDefinition *point=nullptr;for(const auto &candidate:decoded.value().points)if(candidate.id==binding->pointId)point=&candidate;
                if(!point||!((point->kind==PointKind::Status&&point->valueType==ValueType::Boolean)||(point->kind==PointKind::Measurement&&(point->valueType==ValueType::Integer||point->valueType==ValueType::Real))))return {false,"MODEL_EV8000_EXTENSION_INVALID"};
            }
            for(const auto &binding:decoded.value().bindings)if(binding.enabled&&binding.channelId.value==id&&binding.mode==BindingMode::DataOutput&&!channelBindings.contains(binding.id.value))return {false,"MODEL_EV8000_EXTENSION_INVALID"};
        }
        if(seenChannels!=evIds)return {false,"MODEL_EV8000_EXTENSION_INVALID"};
    }
    // Reject an IEC 104 output that the linked Framework cannot hold before
    // publication, even while older 100k-capacity nodes remain supported.
    QHash<QString, qsizetype> outputPointsByChannel;
    for (const auto &binding : decoded.value().bindings) {
        if (binding.enabled && binding.mode == PowerComm::App::BindingMode::DataOutput
            && std::holds_alternative<PowerComm::App::Iec104Address>(binding.address)
            && ++outputPointsByChannel[binding.channelId.value] > PowerComm::Iec104::Iec104Server::MaximumPointCount)
            return {false,"MODEL_IEC104_OUTPUT_CAPACITY"};
    }
    const PowerComm::App::ProjectValidator validator;
    if (!validator.validate(decoded.value()).isValid()) return {false,"FRAMEWORK_MODEL_STATIC_INVALID"};
    for (const auto &binding:decoded.value().bindings) {
        // CP24 has no date/hour. The center cannot preserve partial timestamps
        // yet; do not silently turn TI16 into an untimed cumulative value.
        if (const auto *address=std::get_if<PowerComm::App::Iec104Address>(&binding.address);
            address && address->typeId==16 && binding.mode==PowerComm::App::BindingMode::DataInput)
            return {false,"IEC104_COUNTER_PARTIAL_TIME_UNSUPPORTED"};
        if (!binding.enabled) continue;
        const auto *address=std::get_if<PowerComm::App::Iec61850Address>(&binding.address);
        if (!address) continue;
        for (const auto &reference:{address->valueReference,address->qualityReference,address->timestampReference}) {
            const auto fc=reference.section('$',1,1);
            if (!reference.isEmpty() && fc!="ST" && fc!="MX") return {false,"FRAMEWORK_MODEL_CONTROL_UNSUPPORTED"};
        }
    }
    QTemporaryDir directory;
    PowerComm::App::ResolvedProjectResources resources;
    if (!resolve(originalObject,&directory,&resources)) return {false,"FRAMEWORK_MODEL_RESOURCE_INVALID"};
    if (!PowerComm::App::ProjectPreflightValidator{}.validate(decoded.value(),resources).isValid()) return {false,"FRAMEWORK_MODEL_RESOURCE_UNRESOLVED"};
    if(!extension.isUndefined()){
#if defined(POWERCOMM_APP_EXTERNAL_INPUT_V1)
        QVector<PowerComm::App::ExternalInputRoute> routes;
        for(const auto &v:extension.toObject()["routes"].toArray()){
            const auto route=v.toObject();auto json=nativeObject;json.remove("iec61850Resources");json["forwardRules"]=route["outputs"];
            const auto parsed=PowerComm::App::ProjectModelJsonCodec::decode(QJsonDocument(json).toJson(QJsonDocument::Compact));
            if(!parsed)return {false,"MODEL_DERIVED_RULE_INVALID"};
            const auto encoded=PowerComm::App::ProjectModelJsonCodec::encode(parsed.value());
            if(!encoded||QJsonDocument::fromJson(encoded.value()).object()["forwardRules"]!=route["outputs"])return {false,"MODEL_DERIVED_RULE_NOT_CANONICAL"};
            routes.append({route["routeId"].toString(),{route["pointId"].toString()},parsed.value().forwardRules});
        }
        PowerComm::App::ProjectRuntime runtime;
        runtime.setOutputDispatcher([](const PowerComm::App::ChannelId &,const PowerComm::App::PublishRequest &){return PowerComm::App::AppStatus::failure({PowerComm::App::AppErrorCode::InvalidState,"Validation only",{}, {}});});
        if(!runtime.load(decoded.value(),resources)||!runtime.configureExternalInputRoutes(routes))return {false,"MODEL_DERIVED_ROUTE_INVALID"};
#else
        return {false,"FRAMEWORK_EXTERNAL_INPUT_UNAVAILABLE"};
#endif
    }
    return {true,{}};
#else
    Q_UNUSED(modelJson)
    return {false,"FRAMEWORK_APP_VALIDATOR_UNAVAILABLE"};
#endif
}
bool FrameworkAppRuntimeModelValidator::canonicalize(QByteArrayView input,QByteArray *output,QString *error) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (!output || input.isEmpty() || input.size()>ForwardConfigCodec::MaximumModelBytes) return false;
    const auto original=QJsonDocument::fromJson(input.toByteArray()).object();
    static const QSet<QString> keys{"schemaVersion","forwardConflictPolicy","channelFailurePolicy","points","channels","bindings","mappings","mappingGroups","forwardRules","iec61850Resources","scadaMmsAcquisitionV1","scadaDerivedInputs","ev8000Outputs"};
    for (auto it=original.constBegin();it!=original.constEnd();++it) if (!keys.contains(it.key())) return false;
    auto normalized=original;const auto evIds=normalizeEv8000Channels(&normalized);
    const auto decoded=PowerComm::App::ProjectModelJsonCodec::decode(QJsonDocument(normalized).toJson(QJsonDocument::Compact));
    if (!decoded || (decoded.value().schemaVersion!=6 && decoded.value().schemaVersion!=7)) return false;
    const auto encoded=PowerComm::App::ProjectModelJsonCodec::encode(decoded.value());
    if (!encoded) return false;
    auto object=QJsonDocument::fromJson(encoded.value()).object();
    auto inputModel=normalized;inputModel.remove("iec61850Resources");inputModel.remove("scadaMmsAcquisitionV1");inputModel.remove("scadaDerivedInputs");inputModel.remove("ev8000Outputs");
    if (!onlyKnownFields(inputModel,object)) return false;
    restoreEv8000Channels(&object,evIds);
    if (original.contains("scadaMmsAcquisitionV1"))object["scadaMmsAcquisitionV1"]=original["scadaMmsAcquisitionV1"];
    if (original.contains("iec61850Resources")) object.insert("iec61850Resources",original.value("iec61850Resources"));
    if(original.contains("scadaDerivedInputs"))object["scadaDerivedInputs"]=original["scadaDerivedInputs"];
    if(original.contains("ev8000Outputs"))object["ev8000Outputs"]=original["ev8000Outputs"];
    const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
    const auto result=validate(bytes);
    if (!result.valid) {if (error) *error=result.diagnosticCode;return false;}
    *output=bytes;return true;
#else
    Q_UNUSED(input) Q_UNUSED(output)
    if (error) *error="FRAMEWORK_APP_VALIDATOR_UNAVAILABLE";
    return false;
#endif
}
bool FrameworkAppRuntimeModelValidator::inputBindings(QByteArrayView input,QHash<QString,PublishedInputBinding> *output,QString *error) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (!output || input.isEmpty() || input.size()>ForwardConfigCodec::MaximumModelBytes) return false;
    const auto key=QCryptographicHash::hash(input.toByteArray(),QCryptographicHash::Sha256);
    if(inputBindingCache().find(key,output)){if(error)error->clear();return true;}
    const auto decoded=PowerComm::App::ProjectModelJsonCodec::decode(input.toByteArray());
    if (!decoded || (decoded.value().schemaVersion!=6 && decoded.value().schemaVersion!=7)) return false;
    using namespace PowerComm::App;
    QHash<QString,ChannelDefinition> channels;
    QHash<QString,PointDefinition> points;
    for (const auto &channel:decoded.value().channels) channels.insert(channel.id.value,channel);
    for (const auto &point:decoded.value().points) points.insert(point.id.value,point);
    QHash<QString,PublishedInputBinding> result;
    for (const auto &binding:decoded.value().bindings) {
        if (!binding.enabled || binding.mode!=BindingMode::DataInput) continue;
        const auto channel=channels.constFind(binding.channelId.value);
        const auto point=points.constFind(binding.pointId.value);
        if (channel==channels.cend() || !channel->enabled) continue;
        if (point==points.cend() || channel->role!=ChannelRole::Client || result.contains(binding.pointId.value)) return false;
        PublishedInputBinding source;
        source.bindingId=binding.id.value;source.channelId=binding.channelId.value;source.enabled=true;
        source.valueKind=point->valueType==ValueType::Boolean?"singlePoint":point->valueType==ValueType::Integer?"int64":"float64";
        if (const auto *address=std::get_if<Iec104Address>(&binding.address)) {
            source.ioa=address->ioa;source.typeId=address->typeId;source.sourceProtocol="iec104";
            if (address->typeId==3 || address->typeId==31) source.valueKind="doublePoint";
        } else if (const auto *address=std::get_if<Iec61850Address>(&binding.address)) {
            if (channel->protocol!=ProtocolKind::Iec61850 || address->access!=Iec61850Access::Observe) return false;
            source.sourceProtocol="iec61850";
            if (address->doublePoint) source.valueKind="doublePoint";
        } else return false;
        result.insert(binding.pointId.value,source);
    }
    if (result.size()>200000) return false;
    if (result.isEmpty()) {
        // A source-less model is usable only when a real, nonempty derived
        // route set survives full native/load/configure validation. An empty
        // project or a client-supplied empty extension is never a source proof.
        const auto extension = QJsonDocument::fromJson(input.toByteArray()).object().value("scadaDerivedInputs");
        if (!PowerComm::ForwardWire::derivedModelEnvelope(extension) || !validate(input).valid) return false;
    }
    inputBindingCache().insert(key,input.size(),result);
    *output=std::move(result);if(error)error->clear();return true;
#else
    Q_UNUSED(input) Q_UNUSED(output)
    if(error)*error="FRAMEWORK_APP_VALIDATOR_UNAVAILABLE";
    return false;
#endif
}
InputBindingProjectionCacheMetrics FrameworkAppRuntimeModelValidator::inputBindingCacheMetrics(){
    auto &cache=inputBindingCache();QMutexLocker lock(&cache.mutex);return cache.metrics;
}
RuntimeModelProjectionCacheMetrics FrameworkAppRuntimeModelValidator::catalogMetadataCacheMetrics(){
    auto &cache=catalogProjectionCache();QMutexLocker lock(&cache.mutex);return cache.metrics;
}
bool FrameworkAppRuntimeModelValidator::catalogMetadata(QByteArrayView input,
    RuntimeCatalogModelMetadata *output, QString *error) const
{
    return catalogMetadataImpl(input, {}, false, output, error);
}
bool FrameworkAppRuntimeModelValidator::catalogMetadataVerified(QByteArrayView input,
    QByteArrayView expectedSha256, RuntimeCatalogModelMetadata *output, QString *error) const
{
    return catalogMetadataImpl(input, expectedSha256, true, output, error);
}
bool FrameworkAppRuntimeModelValidator::catalogMetadataImpl(QByteArrayView input,
    QByteArrayView expectedSha256, bool verifyDigest, RuntimeCatalogModelMetadata *output, QString *error) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (!output || input.isEmpty() || input.size() > ForwardConfigCodec::MaximumModelBytes) return false;
    if (verifyDigest && expectedSha256.size()!=64) return false;
    const auto key=QCryptographicHash::hash(input,QCryptographicHash::Sha256);
    if (verifyDigest && key.toHex()!=expectedSha256) return false;
    if(catalogProjectionCache().find(key,output)){if(error)error->clear();return true;}
    const auto decoded = PowerComm::App::ProjectModelJsonCodec::decode(input.toByteArray());
    if (!decoded || (decoded.value().schemaVersion != 6 && decoded.value().schemaVersion != 7)) return false;
    using namespace PowerComm::App;
    const auto &model = decoded.value();
    if (model.points.size() > 400000 || model.channels.size() > 4096 || model.bindings.size() > 1048576)
        return false;
    RuntimeCatalogModelMetadata result;
    QHash<QString, ChannelDefinition> channels;
    QHash<QString, qsizetype> pointPositions;
    for (const auto &channel : model.channels) {
        if (channels.contains(channel.id.value)) return false;
        channels.insert(channel.id.value, channel);
        result.channels.append({channel.id.value, channel.name});
    }
    for (const auto &point : model.points) {
        if (pointPositions.contains(point.id.value)) return false;
        pointPositions.insert(point.id.value, result.points.size());
        QString kind = point.valueType == ValueType::Boolean ? QStringLiteral("single_point")
            : point.kind == PointKind::Status ? QStringLiteral("enumeration") : QStringLiteral("analog");
        result.points.append({point.id.value, point.name, point.unit, kind, {}});
    }
    QSet<QString> bindingIds;
    for (const auto &binding : model.bindings) {
        if (binding.mode != BindingMode::DataInput) continue;
        const auto channel = channels.constFind(binding.channelId.value);
        const auto point = pointPositions.constFind(binding.pointId.value);
        if (channel == channels.cend() || point == pointPositions.cend()
            || bindingIds.contains(binding.id.value)) return false;
        bindingIds.insert(binding.id.value);
        bool eligible = channel->role == ChannelRole::Client;
        auto &metadata = result.points[point.value()];
        if (const auto *address = std::get_if<Iec104Address>(&binding.address)) {
            eligible = eligible && channel->protocol == ProtocolKind::Iec104;
            if (address->typeId == 3 || address->typeId == 31) metadata.valueKind = QStringLiteral("double_point");
            if (address->typeId == 15 || address->typeId == 16 || address->typeId == 37)
                metadata.valueKind = QStringLiteral("counter");
        } else if (const auto *address = std::get_if<Iec61850Address>(&binding.address)) {
            if (address->doublePoint) metadata.valueKind = QStringLiteral("double_point");
            eligible = eligible && channel->protocol == ProtocolKind::Iec61850
                && address->access == Iec61850Access::Observe;
        } else eligible = false;
        metadata.inputs.append({binding.channelId.value, binding.id.value,
            binding.enabled && channel->enabled && eligible});
    }
    catalogProjectionCache().insert(key,input.size(),result);
    *output = std::move(result);
    if (error) error->clear();
    return true;
#else
    Q_UNUSED(input) Q_UNUSED(expectedSha256) Q_UNUSED(verifyDigest) Q_UNUSED(output)
    if (error) *error = QStringLiteral("FRAMEWORK_APP_VALIDATOR_UNAVAILABLE");
    return false;
#endif
}
}
