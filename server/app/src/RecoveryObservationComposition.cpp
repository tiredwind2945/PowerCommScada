#include "powercommscada/app/RecoveryObservationComposition.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDebug>
#include <algorithm>
namespace powercommscada::app {
namespace {
void observationRejected(const char *stage,QString code={}){
 if(code.isEmpty()||code.size()>96||std::any_of(code.cbegin(),code.cend(),[](QChar c){return !(c>=u'A'&&c<=u'Z')&&!(c>=u'0'&&c<=u'9')&&c!=u'_';}))code=QStringLiteral("UNAVAILABLE");
 qWarning().noquote()<<"RECOVERY_OBSERVATION_REJECTED"<<stage<<code;
}
}

RecoveryObservationInputPersister createMySqlRecoveryObservationPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets,std::function<bool(const QJsonObject &)> committed){
    return [settings,secrets=std::move(secrets),committed=std::move(committed)](const QByteArray &payload)->std::optional<alarm::RecoveryObservationReceipt>{
        namespace R=PowerComm::ForwardWire::Recovery;
        if(!settings.enabled||!secrets||payload.size()>R::MaximumBatchBytes){observationRejected("configuration_or_budget");return std::nullopt;}
        const auto batch=QJsonDocument::fromJson(payload).object();if(!R::batch(batch)){observationRejected("batch_shape");return std::nullopt;}
        QString password;struct Wipe{QString &v;~Wipe(){v.detach();for(auto &c:v)c=QChar{};v.clear();}}wipe{password};
        if(!settings.mysql.allowEmptyPassword){const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded()){observationRejected("secret");return std::nullopt;}password=QString::fromUtf8(secret.value->bytes());}
        persistence::mysql::MySqlProbeConfig c;c.host=settings.mysql.host;c.port=settings.mysql.port;c.databaseName=settings.mysql.databaseName;c.username=settings.mysql.username;c.connectOptions=settings.mysql.connectOptions;
        auto points=persistence::mysql::MySqlLogicalPointRepository::connect(c,password);if(!points){observationRejected("source_connection",points.error().diagnosticCode);return std::nullopt;}
        auto inbox=persistence::mysql::MySqlRecoveryObservationRepository::connect(c,password);if(!inbox){observationRejected("inbox_connection",inbox.error().diagnosticCode);return std::nullopt;}
        QHash<QString,QHash<QString,integration::forward_::PublishedInputBinding>> originals;
        const auto rows=batch["records"].toArray();
        for(const auto &v:rows){const auto r=v.toObject(),ctx=r["context"].toObject();const auto revision=ctx["configRevision"].toString();
            if(!originals.contains(revision)){auto bindings=points.value()->publishedForwardInputBindings(batch["projectId"].toString(),revision,batch["nodeId"].toString(),true);if(!bindings){observationRejected("published_sources",bindings.error().diagnosticCode);return std::nullopt;}originals.insert(revision,bindings.takeValue());}
            if(r["kind"]==QJsonValue("gap"))continue;
            if(r["kind"]==QJsonValue("clockFence")||r["kind"]==QJsonValue("sourceValidity")){
                const auto bindings=originals.constFind(revision);const auto sources=r["fence"].toObject()["sources"].toArray();if(sources.size()!=bindings->size()){observationRejected("fence_source_count");return std::nullopt;}
                for(const auto &v:sources){const auto source=v.toObject();const auto binding=bindings->constFind(source["pointId"].toString());if(binding==bindings->cend()||!binding->enabled||binding->bindingId!=source["bindingId"].toString()||binding->channelId!=source["channelId"].toString()){observationRejected("fence_source_binding");return std::nullopt;}}continue;
            }
            const auto point=r["point"].toObject();const auto bindings=originals.constFind(revision);const auto binding=bindings->constFind(point["pointId"].toString());
            if(binding==bindings->cend()||!binding->enabled||binding->bindingId!=point["bindingId"].toString()||binding->channelId!=point["channelId"].toString()){observationRejected("point_source_binding");return std::nullopt;}
            const auto quality=point["quality"].toObject(),raw=quality["raw"].toObject();const auto kind=point["value"].toObject()["kind"].toString();
            if(!raw.isEmpty()&&raw["protocol"]!=QJsonValue(binding->sourceProtocol)){observationRejected("point_source_protocol");return std::nullopt;}
            if(binding->sourceProtocol=="iec61850"){
                if(kind!=binding->valueKind||(!raw.isEmpty()&&raw["bits"].toString().toULongLong()>8191)||(raw.isEmpty()&&quality["validity"]==QJsonValue("good"))){observationRejected("iec61850_point_shape");return std::nullopt;}
            }else if(binding->sourceProtocol=="iec104"){
                const auto type=binding->typeId;const bool compatible=((type==1||type==2||type==30)&&kind=="singlePoint")||((type==3||type==4||type==31)&&kind=="doublePoint")
                    ||((type==11||type==12||type==15||type==35||type==37)&&kind=="int64")||((type==9||type==10||type==13||type==14||type==34||type==36)&&kind=="float64");if(!compatible){observationRejected("iec104_point_type");return std::nullopt;}
            }else{observationRejected("unsupported_source_protocol");return std::nullopt;}
        }
        const auto receipt=inbox.value()->persist(batch["streamId"].toString(),rows);if(!receipt){observationRejected("inbox_persist",receipt.error().diagnosticCode);return std::nullopt;}if(committed&&!committed(batch)){observationRejected("live_consumer");return std::nullopt;}return receipt.value();
    };
}
RecoveryObservationBoundaryPersister createMySqlRecoveryObservationBoundaryPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets){
    return [settings,secrets=std::move(secrets)](const QJsonObject &boundary)->persistence::DbResult<bool>{
        const auto unavailable=[](){return persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("OBSERVATION_BOUNDARY_UNAVAILABLE"),true});};
        if(!settings.enabled||!secrets)return unavailable();QString password;struct Wipe{QString &v;~Wipe(){v.detach();for(auto &c:v)c=QChar{};v.clear();}}wipe{password};
        if(!settings.mysql.allowEmptyPassword){const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded())return unavailable();password=QString::fromUtf8(secret.value->bytes());}
        persistence::mysql::MySqlProbeConfig c;c.host=settings.mysql.host;c.port=settings.mysql.port;c.databaseName=settings.mysql.databaseName;c.username=settings.mysql.username;c.connectOptions=settings.mysql.connectOptions;
        auto inbox=persistence::mysql::MySqlRecoveryObservationRepository::connect(c,password);if(!inbox){observationRejected("boundary_connection",inbox.error().diagnosticCode);return unavailable();}auto result=inbox.value()->appendBoundary(boundary);if(!result)observationRejected("boundary_persist",result.error().diagnosticCode);return result;
    };
}
}
