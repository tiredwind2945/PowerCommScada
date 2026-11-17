#include "managedconfigsnapshot.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <filesystem>

namespace PowerCommForwarder::Scada {
namespace {

bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}

bool stableId(const QJsonValue &value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return value.isString() && pattern.match(value.toString()).hasMatch();
}

bool validModel(const QByteArray &model)
{
    return !model.isEmpty()
        && model.size() <= ConfigPublicationCodec::MaximumModelBytes;
}

} // namespace

bool ManagedConfigSnapshotStore::confirmedAbsent() const
{
    if (!enabled()) return false;
    const QFileInfo bundleReceipt(bundleDirectory()+"/committed.json");
    if (bundleReceipt.exists() || bundleReceipt.isSymLink()) return false;
    std::error_code error;
    const auto path=std::filesystem::u8path(m_path.toUtf8().constData());
    const auto status=std::filesystem::symlink_status(path,error);
    if (status.type()!=std::filesystem::file_type::not_found || (error && error!=std::errc::no_such_file_or_directory)) return false;
    error.clear();
    // Missing parent, permission errors and dangling links cannot prove absence.
    return std::filesystem::is_directory(path.parent_path(),error) && !error;
}

bool ManagedConfigSnapshotStore::save(const PrepareConfig &request,
                                      QString *error) const
{
    const auto &context = request.context;
    if (!enabled() || !stableId(context.projectId)
        || !stableId(context.nodeId) || !stableId(context.publicationId)
        || !stableId(context.configRevision)
        || !validModel(request.projectModelJson)
        || QCryptographicHash::hash(request.projectModelJson,
                                    QCryptographicHash::Sha256).toHex()
               != context.modelSha256)
        return fail(u"已应用配置快照参数无效", error);
    if (QFileInfo(m_path).isSymLink())
        return fail(u"已应用配置快照路径不可为符号链接", error);
    const int modelVersion=QJsonDocument::fromJson(request.projectModelJson).object().value("schemaVersion").toInt(6);
    if(modelVersion!=6&&modelVersion!=7)return fail(u"已应用配置快照模型版本无效",error);

    QJsonObject object{
        {QStringLiteral("formatVersion"), 1},
        {QStringLiteral("projectId"), context.projectId},
        {QStringLiteral("nodeId"), context.nodeId},
        {QStringLiteral("publicationId"), context.publicationId},
        {QStringLiteral("configRevision"), context.configRevision},
        {QStringLiteral("modelSchemaVersion"), modelVersion},
        {QStringLiteral("modelBytes"), request.projectModelJson.size()},
        {QStringLiteral("modelSha256"), QString::fromLatin1(context.modelSha256)},
        {QStringLiteral("projectModelBase64"),
         QString::fromLatin1(request.projectModelJson.toBase64())},
    };
    const QByteArray recordHash = QCryptographicHash::hash(
        QJsonDocument(object).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex();
    object.insert(QStringLiteral("snapshotSha256"),
                  QString::fromLatin1(recordHash));
    const QByteArray encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > ConfigPublicationCodec::MaximumPrepareBytes)
        return fail(u"已应用配置快照超限", error);
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(u"已应用配置快照无法写入", error);
    if (!file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(encoded) != encoded.size() || !file.commit())
        return fail(u"已应用配置快照提交失败", error);
    return true;
}

bool ManagedConfigSnapshotStore::saveBundle(const ConfigContext &c,quint64 generation,QString *error) const
{
    static const QRegularExpression sha("^[0-9a-f]{64}$");
    if(!enabled()||!generation||!stableId(c.projectId)||!stableId(c.nodeId)||!stableId(c.publicationId)
        ||!stableId(c.configRevision)||!sha.match(QString::fromLatin1(c.modelSha256)).hasMatch()||QFileInfo(m_path).isSymLink())
        return fail(u"分块配置提交指针无效",error);
    QJsonObject o{{"formatVersion",2},{"projectId",c.projectId},{"nodeId",c.nodeId},{"publicationId",c.publicationId},
        {"configRevision",c.configRevision},{"manifestSha256",QString::fromLatin1(c.modelSha256)},{"bundleGeneration",QString::number(generation)}};
    o["snapshotSha256"]=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
    const auto bytes=QJsonDocument(o).toJson(QJsonDocument::Compact);
    QSaveFile file(m_path);file.setDirectWriteFallback(false);
    if(!file.open(QIODevice::WriteOnly)||!file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
        ||file.write(bytes)!=bytes.size()||!file.commit())return fail(u"分块配置提交指针保存失败",error);
    return true;
}

bool ManagedConfigSnapshotStore::load(ManagedConfigSnapshot *snapshot,
                                      QString *error) const
{
    if (!enabled() || !snapshot || QFileInfo(m_path).isSymLink())
        return fail(u"已应用配置快照路径无效", error);
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1
        || file.size() > ConfigPublicationCodec::MaximumPrepareBytes)
        return fail(u"已应用配置快照不可读取或超限", error);
    const QByteArray payload = file.read(ConfigPublicationCodec::MaximumPrepareBytes + 1);
    if (payload.size() != file.size())
        return fail(u"已应用配置快照读取不完整", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"已应用配置快照格式无效", error);
    QJsonObject object = document.object();
    if(object["formatVersion"]==2) {
        static const QRegularExpression sha("^[0-9a-f]{64}$");
        if(object.size()!=8||!stableId(object["projectId"])||!stableId(object["nodeId"])
            ||!stableId(object["publicationId"])||!stableId(object["configRevision"])
            ||!sha.match(object["manifestSha256"].toString()).hasMatch())return fail(u"分块配置提交指针字段无效",error);
        const auto hash=object.take("snapshotSha256").toString().toLatin1();
        if(hash!=QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())return fail(u"分块配置提交指针摘要无效",error);
        const auto gen=object["bundleGeneration"].toString();const auto generation=gen.toULongLong();
        if(!generation||QString::number(generation)!=gen)return fail(u"分块配置提交代次无效",error);
        ManagedConfigSnapshot value;value.projectId=object["projectId"].toString();value.nodeId=object["nodeId"].toString();
        value.publicationId=object["publicationId"].toString();value.configRevision=object["configRevision"].toString();
        value.partitioned=true;value.manifestSha256=object["manifestSha256"].toString().toLatin1();value.bundleGeneration=generation;
        *snapshot=std::move(value);return true;
    }
    if (object.size() != 10
        || object.value(QStringLiteral("formatVersion")) != 1
        || (object.value(QStringLiteral("modelSchemaVersion")) != 6 && object.value(QStringLiteral("modelSchemaVersion")) != 7)
        || !stableId(object.value(QStringLiteral("projectId")))
        || !stableId(object.value(QStringLiteral("nodeId")))
        || !stableId(object.value(QStringLiteral("publicationId")))
        || !stableId(object.value(QStringLiteral("configRevision"))))
        return fail(u"已应用配置快照版本或标识无效", error);
    const QJsonValue recordHash = object.take(QStringLiteral("snapshotSha256"));
    if (!recordHash.isString()
        || QCryptographicHash::hash(
               QJsonDocument(object).toJson(QJsonDocument::Compact),
               QCryptographicHash::Sha256).toHex()
               != recordHash.toString().toLatin1())
        return fail(u"已应用配置快照记录摘要无效", error);
    const QJsonValue modelBytes = object.value(QStringLiteral("modelBytes"));
    const QJsonValue hash = object.value(QStringLiteral("modelSha256"));
    const QJsonValue base64 = object.value(QStringLiteral("projectModelBase64"));
    if (!modelBytes.isDouble() || modelBytes.toDouble() < 1
        || modelBytes.toDouble() > ConfigPublicationCodec::MaximumModelBytes
        || modelBytes.toDouble() != qint64(modelBytes.toDouble())
        || !hash.isString() || !base64.isString()
        || base64.toString().size() > ((ConfigPublicationCodec::MaximumModelBytes + 2) / 3) * 4)
        return fail(u"已应用配置快照模型元数据无效", error);
    const QByteArray encoded = base64.toString().toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(
        encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.toBase64() != encoded
        || decoded.decoded.size() != qsizetype(modelBytes.toDouble())
        || QCryptographicHash::hash(decoded.decoded,
                                    QCryptographicHash::Sha256).toHex()
               != hash.toString().toLatin1())
        return fail(u"已应用配置快照模型摘要无效", error);
    ManagedConfigSnapshot candidate;
    candidate.projectId = object.value(QStringLiteral("projectId")).toString();
    candidate.nodeId = object.value(QStringLiteral("nodeId")).toString();
    candidate.publicationId = object.value(QStringLiteral("publicationId")).toString();
    candidate.configRevision = object.value(QStringLiteral("configRevision")).toString();
    candidate.projectModelJson = decoded.decoded;
    const auto modelVersion=QJsonDocument::fromJson(candidate.projectModelJson).object().value("schemaVersion");
    if(!modelVersion.isUndefined() && modelVersion!=object.value("modelSchemaVersion"))return fail(u"已应用配置快照模型版本不一致",error);
    *snapshot = std::move(candidate);
    return true;
}

} // namespace PowerCommForwarder::Scada
