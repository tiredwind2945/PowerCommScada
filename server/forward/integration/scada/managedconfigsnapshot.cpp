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

    QJsonObject object{
        {QStringLiteral("formatVersion"), 1},
        {QStringLiteral("projectId"), context.projectId},
        {QStringLiteral("nodeId"), context.nodeId},
        {QStringLiteral("publicationId"), context.publicationId},
        {QStringLiteral("configRevision"), context.configRevision},
        {QStringLiteral("modelSchemaVersion"), 6},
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
    if (object.size() != 10
        || object.value(QStringLiteral("formatVersion")) != 1
        || object.value(QStringLiteral("modelSchemaVersion")) != 6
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
        || base64.toString().size() > 11184812)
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
    *snapshot = std::move(candidate);
    return true;
}

} // namespace PowerCommForwarder::Scada
