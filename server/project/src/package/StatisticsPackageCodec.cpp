#include "powercommscada/project/StatisticsPackageCodec.h"
#include "powercommscada/statistics/StatisticsConsumer.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <limits>
namespace powercommscada::project {
namespace {
bool number(const QJsonValue &v,quint64 *out=nullptr) {bool ok=false;const auto n=v.toString().toULongLong(&ok);if(out)*out=n;return ok&&QString::number(n)==v.toString();}
bool id(const QJsonValue &v){return equipment::isEquipmentIdentifier(v.toString());}
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QString hash(QByteArrayView b){return QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex());}
}
QStringList StatisticsPackageCodec::kinds(){return {"runs","batches","intervals","edges","totals"};}
QStringList StatisticsPackageCodec::columns(QStringView kind){
    if(kind==u"runs")return {"project_id","run_id","revision_id","plan_sha256","enabled_from_ns","row_version","plan_bytes","checkpoint_bytes"};
    if(kind==u"batches")return {"project_id","run_id","node_id","stream_id","from_sequence","next_sequence","result_version","input_sha256","input_bytes"};
    if(kind==u"intervals")return {"project_id","run_id","equipment_id","signal_role","from_ns","through_ns","duration_ns","signal_state","unknown_reason","from_sequence","through_sequence"};
    if(kind==u"edges")return {"project_id","run_id","equipment_id","signal_role","node_id","stream_id","sequence","utc_ns","active"};
    if(kind==u"totals")return {"project_id","equipment_id","signal_role","day_key","active_ns","inactive_ns","unknown_ns","activations","deactivations"};
    return {};
}
PackageParticipantDescriptor StatisticsPackageCodec::descriptor(QStringView kind){
    return {"statistics."+kind.toString(),"statistics",1,kind==u"runs"?QStringList{"project.metadata","equipment.directory"}:QStringList{"statistics.runs"},{PackageCoverage::FullBackup},65};
}
bool StatisticsPackageCodec::decode(QStringView kind,QByteArrayView raw,ProjectPackageImportMode mode,std::optional<QJsonObject> *out,QString *error){
    auto fail=[&]{if(error)*error=QStringLiteral("STATISTICS_BACKUP_INVALID");return false;};
    const auto fields=columns(kind);if(!out||fields.isEmpty()||raw.size()>16*1024*1024)return fail();
    const auto doc=QJsonDocument::fromJson(raw.toByteArray());if(!doc.isObject())return fail();const auto o=doc.object();
    if(o.size()!=3||o["schemaVersion"]!=1||o["kind"].toString()!=kind||!o["record"].isObject())return fail();
    auto r=o["record"].toObject();if(r.size()!=fields.size())return fail();
    for(const auto &field:fields) {
        if(!r.contains(field))return fail();
        if(field.endsWith("_bytes")){if(!r[field].isObject())return fail();}
        else if(!r[field].isString())return fail();
        if(field.endsWith("_id")&&!id(r[field]))return fail();
        if((field.endsWith("_ns")||field.endsWith("_sequence")||field=="sequence"||field.endsWith("_version")||field=="activations"||field=="deactivations")&&!number(r[field]))return fail();
    }
    if(r.contains("signal_role")&&r["signal_role"]!="running"&&r["signal_role"]!="fault")return fail();
    if(kind==u"runs") {
        statistics::Plan p;quint64 from;
        if(!statistics::decodePlan(r["plan_bytes"].toObject(),&p)||r["plan_sha256"]!=QString::fromLatin1(p.sha256.toHex())
            ||p.projectId!=r["project_id"]||p.revisionId!=r["revision_id"]||!number(r["enabled_from_ns"],&from)
            ||from>quint64(std::numeric_limits<qint64>::max())||r["row_version"]=="0")return fail();
        const auto checkpoint=r["checkpoint_bytes"].toObject();statistics::StatisticsConsumer consumer(p,qint64(from));
        if(checkpoint.size()!=3||checkpoint["schemaVersion"]!=1||!checkpoint["tails"].isObject()||!consumer.restore(checkpoint["consumer"].toObject()))return fail();
        const auto tails=checkpoint["tails"].toObject();if(tails.size()>p.devices.size()*2)return fail();
        for(auto i=tails.begin();i!=tails.end();++i){const auto parts=i.key().split('/');if(parts.size()!=2||!p.devices.contains(parts[0])||(parts[1]!="running"&&parts[1]!="fault")||!i->isObject())return fail();}
    } else if(kind==u"batches") {
        statistics::EvidenceBatch b;const auto input=bytes(r["input_bytes"].toObject());
        if(!statistics::decodeEvidenceBatch(input,&b)||r["input_sha256"]!=hash(input)||b.projectId!=r["project_id"]||b.nodeId!=r["node_id"]||b.streamId!=r["stream_id"]
            ||QString::number(b.records.first().input.sequence)!=r["from_sequence"]||QString::number(b.records.last().input.sequence+1)!=r["next_sequence"]||r["result_version"].toString().toULongLong()<2)return fail();
    } else if(kind==u"intervals") {
        if(r["signal_state"]!="active"&&r["signal_state"]!="inactive"&&r["signal_state"]!="unknown")return fail();
        if(r["through_ns"].toString().toULongLong()<=r["from_ns"].toString().toULongLong()||r["unknown_reason"].toString().size()>128)return fail();
    } else if(kind==u"edges") {
        if(r["active"]!="0"&&r["active"]!="1")return fail();if(r["sequence"]=="0")return fail();
    } else if(kind==u"totals") {
        const auto day=r["day_key"].toString();if(day!="all"&&QDate::fromString(day,Qt::ISODate).toString(Qt::ISODate)!=day)return fail();
    }
    // The restored prefix is evidence, never a live timer. A runtime installer
    // must open a new epoch and prove the post-restore coverage separately.
    if(mode==ProjectPackageImportMode::BackupRestore)*out=o;else out->reset();return true;
}
}
