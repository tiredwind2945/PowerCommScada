#include "powercommscada/project/HistorySamplePackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <utility>

namespace powercommscada::project {
namespace {
bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}
}  // namespace

PackageParticipantDescriptor HistorySamplePackageCodec::descriptor()
{
    return {QStringLiteral("history.samples"), QStringLiteral("history"),
            SchemaVersion, {QStringLiteral("project.metadata")},
            {PackageCoverage::FullBackup}};
}

PackageParticipantDescriptor HistorySamplePackageCodec::calculatedDescriptor() {
    auto result=descriptor();result.participantId=QStringLiteral("history.calculatedSamples");
    result.dependencies.append(QStringLiteral("project.calculationConfiguration"));result.introducedSourceSchemaVersion=41;return result;
}
QByteArray HistorySamplePackageCodec::encodeCalculated(const history::HistorySample &sample) {
    QByteArray bytes;if(!sample.calculated||!history::HistorySampleCodec::encode(sample,&bytes))return {};
    return QJsonDocument(QJsonObject{{"recordType","calculatedHistorySample"},{"schemaVersion",1},{"sample",*sample.calculated}}).toJson(QJsonDocument::Compact);
}
bool HistorySamplePackageCodec::decodeCalculated(QByteArrayView payload,ProjectPackageImportMode mode,std::optional<history::HistorySample> *sample,QString *error) {
    if(!sample||payload.isEmpty()||payload.size()>100*1024)return fail(u"计算历史包大小或输出无效",error);
    const auto doc=QJsonDocument::fromJson(payload.toByteArray());if(!doc.isObject())return fail(u"计算历史包不是对象",error);
    const auto o=doc.object();history::HistorySample result;
    if(o.size()!=3||o["recordType"]!=QJsonValue("calculatedHistorySample")||o["schemaVersion"]!=QJsonValue(1)||!o["sample"].isObject()||!history::HistorySampleCodec::fromCalculated(o["sample"].toObject(),&result,error))return fail(u"计算历史包内容无效",error);
    if(mode==ProjectPackageImportMode::BackupRestore)*sample=std::move(result);else sample->reset();if(error)error->clear();return true;
}

QByteArray HistorySamplePackageCodec::encode(const history::HistorySample &sample)
{
    QByteArray bytes;
    if (sample.calculated || !history::HistorySampleCodec::encode(sample, &bytes)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("recordType"), QStringLiteral("historySample")},
        {QStringLiteral("schemaVersion"), static_cast<int>(SchemaVersion)},
        {QStringLiteral("projectId"), sample.identity.projectId},
        {QStringLiteral("pointId"), sample.point.pointId},
        {QStringLiteral("nodeId"), sample.identity.nodeId},
        {QStringLiteral("instanceId"), sample.identity.instanceId},
        {QStringLiteral("streamId"), sample.identity.streamId},
        {QStringLiteral("sessionEpoch"), QString::number(sample.sessionEpoch)},
        {QStringLiteral("sequence"), QString::number(sample.sequence)},
        {QStringLiteral("sampleBase64"), QString::fromLatin1(bytes.toBase64())},
    }).toJson(QJsonDocument::Compact);
}

bool HistorySamplePackageCodec::decode(QByteArrayView payload,
                                      ProjectPackageImportMode mode,
                                      std::optional<history::HistorySample> *sample,
                                      QString *error)
{
    if (!sample || payload.isEmpty() || payload.size() > 100 * 1024)
        return fail(u"历史样本包记录大小或输出无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"历史样本包记录不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("pointId"),
        QStringLiteral("nodeId"), QStringLiteral("instanceId"),
        QStringLiteral("streamId"), QStringLiteral("sessionEpoch"),
        QStringLiteral("sequence"), QStringLiteral("sampleBase64")};
    if (object.size() != keys.size()
        || object.value(QStringLiteral("recordType")) != QStringLiteral("historySample")
        || object.value(QStringLiteral("schemaVersion")).toInt(-1)
               != static_cast<int>(SchemaVersion))
        return fail(u"历史样本包字段或版本无效", error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()) || (it.key() != QStringLiteral("schemaVersion")
            && !it.value().isString()))
            return fail(u"历史样本包字段类型无效", error);
    const QByteArray encoded = object.value(QStringLiteral("sampleBase64"))
        .toString().toLatin1();
    const QByteArray bytes = QByteArray::fromBase64(encoded,
        QByteArray::AbortOnBase64DecodingErrors);
    history::HistorySample result;
    bool epochOk = false;
    bool sequenceOk = false;
    const quint64 epoch = object.value(QStringLiteral("sessionEpoch"))
        .toString().toULongLong(&epochOk);
    const quint64 sequence = object.value(QStringLiteral("sequence"))
        .toString().toULongLong(&sequenceOk);
    if (bytes.toBase64() != encoded || !epochOk || !sequenceOk
        || !history::HistorySampleCodec::decode(bytes, &result) || result.calculated
        || result.identity.projectId != object.value(QStringLiteral("projectId")).toString()
        || result.point.pointId != object.value(QStringLiteral("pointId")).toString()
        || result.identity.nodeId != object.value(QStringLiteral("nodeId")).toString()
        || result.identity.instanceId != object.value(QStringLiteral("instanceId")).toString()
        || result.identity.streamId != object.value(QStringLiteral("streamId")).toString()
        || result.sessionEpoch != epoch || result.sequence != sequence)
        return fail(u"历史样本包索引与载荷不一致", error);
    if (mode == ProjectPackageImportMode::BackupRestore)
        *sample = std::move(result);
    else sample->reset();
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::project
