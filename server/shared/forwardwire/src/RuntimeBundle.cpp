#include <powercomm/forwardwire/RuntimeBundle.h>
#include <powercomm/controlwire/ForwardControlCapacity.h>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <cmath>
#include <algorithm>
#include <tuple>

namespace PowerComm::ForwardWire {
namespace {
bool fail(QStringView code, QString *error)
{
    if (error) *error = code.toString();
    return false;
}
bool id(QStringView value)
{
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return expression.matchView(value).hasMatch();
}
bool hash(const QByteArray &value)
{
    return value.size() == 64 && std::all_of(value.cbegin(), value.cend(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
bool keys(const QJsonObject &object, const QSet<QString> &expected)
{
    const auto names = object.keys();
    return QSet<QString>(names.begin(), names.end()) == expected;
}
bool number(const QJsonValue &value, qsizetype maximum)
{
    return value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= maximum
        && std::floor(value.toDouble()) == value.toDouble();
}
QByteArray digest(QByteArrayView bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
bool validateIec104ControlInventory(const QJsonObject &inventory,const QSet<QString> &channels)
{
    if(inventory.isEmpty())return true;
    const auto rows=inventory.value("rows").toArray();
    if(!keys(inventory,{"schemaVersion","rows"})||inventory.value("schemaVersion")!=1
        ||!inventory.value("rows").isArray()||rows.isEmpty()||rows.size()>PowerComm::ControlWire::MaximumForwardControlRoutes)return false;
    using RowOrder=std::tuple<QString,int,int,QString,QString>;
    std::optional<RowOrder> previous;
    QSet<QString> commandKeys;
    QHash<QString,QString> bindings;
    for(const auto &value:rows){
        const auto row=value.toObject();
        const auto destination=row.value("destinationId").toString(),target=row.value("targetId").toString();
        const auto channel=row.value("channelId").toString(),action=row.value("action").toString(),mode=row.value("downstreamMode").toString();
        if(!value.isObject()||!keys(row,{"destinationId","targetId","action","upstreamCa","upstreamIoa","channelId",
            "downstreamCa","downstreamIoa","downstreamMode"})
            ||!id(destination)||!id(target)||!id(channel)||!channels.contains(channel)
            ||(action!="open"&&action!="close"&&action!="setpoint")||(mode!="direct"&&mode!="selectBeforeExecute"))return false;
        for(const auto &key:{"upstreamCa","downstreamCa"})if(!number(row.value(key),65535)||!row.value(key).toInt())return false;
        for(const auto &key:{"upstreamIoa","downstreamIoa"})if(!number(row.value(key),0xffffff)||!row.value(key).toInt())return false;
        const int upstreamCa=row.value("upstreamCa").toInt(),upstreamIoa=row.value("upstreamIoa").toInt();
        const RowOrder order{destination,upstreamCa,upstreamIoa,action,target};
        if(previous&&order<=*previous)return false;
        previous=order;
        const auto upstream=destination+"/"+QString::number(upstreamCa)+"/"+QString::number(upstreamIoa)
            +(action=="setpoint"?"/50":"/45");
        const auto key=upstream+"/"+action;
        const auto binding=channel+"/"+QString::number(row.value("downstreamCa").toInt())+"/"
            +QString::number(row.value("downstreamIoa").toInt())+"/"+mode;
        if(commandKeys.contains(key)||(bindings.contains(upstream)&&bindings.value(upstream)!=binding))return false;
        commandKeys.insert(key);bindings.insert(upstream,binding);
    }
    return true;
}
}

QByteArray runtimeBundleIec104ControlInventorySha256(const RuntimeBundleManifest &manifest)
{
    if(manifest.iec104ControlInventory.isEmpty()||!validateRuntimeBundleManifest(manifest))return {};
    return digest(QJsonDocument(manifest.iec104ControlInventory).toJson(QJsonDocument::Compact));
}

bool validateRuntimeBundleManifest(const RuntimeBundleManifest &manifest, QString *error)
{
    if (!id(manifest.projectId) || !id(manifest.revisionId) || !id(manifest.nodeId)
        || manifest.nodeId == u"unassigned" || !manifest.sourceRowVersion || !hash(manifest.planSha256)
        || (manifest.schemaVersion != 1 && manifest.schemaVersion != 2)
        || manifest.partitions.isEmpty() || manifest.partitions.size() > RuntimePartitionLimits::Partitions
        || manifest.blocks.isEmpty() || manifest.blocks.size() > RuntimeBundleLimits::Blocks)
        return fail(u"RUNTIME_BUNDLE_MANIFEST_INVALID", error);
    QHash<QString, qsizetype> expected, actual;
    QSet<QString> channels;
    qsizetype points = 0;
    QString last;
    for (const auto &partition : manifest.partitions) {
        if (!id(partition.partitionId) || partition.partitionId <= last || !id(partition.channelId)
            || partition.pointCount < 0 || partition.pointCount > (manifest.schemaVersion == 2 ? RuntimePartitionLimits::ExtendedPointsPerPartition : RuntimePartitionLimits::PointsPerPartition))
            return fail(u"RUNTIME_BUNDLE_PARTITION_INVALID", error);
        last = partition.partitionId;
        expected.insert(partition.partitionId, partition.pointCount);
        channels.insert(partition.channelId);
        points += partition.pointCount;
    }
    if (!points || points > RuntimePartitionLimits::Points || channels.size() > RuntimePartitionLimits::Channels)
        return fail(u"RUNTIME_BUNDLE_CAPACITY", error);
    if(!validateIec104ControlInventory(manifest.iec104ControlInventory,channels))
        return fail(u"RUNTIME_BUNDLE_IEC104_CONTROL_INVENTORY_INVALID",error);
    qsizetype bytes = 0;
    QString previousPartition;
    for (const auto &block : manifest.blocks) {
        if (!expected.contains(block.partitionId) || block.partitionId < previousPartition
            || !hash(block.sha256) || block.byteCount <= 0 || block.byteCount > RuntimeBundleLimits::BlockBytes
            || block.pointCount <= 0 || block.pointCount > RuntimePartitionLimits::ModelBlockPoints)
            return fail(u"RUNTIME_BUNDLE_BLOCK_INVALID", error);
        previousPartition = block.partitionId;
        bytes += block.byteCount;
        actual[block.partitionId] += block.pointCount;
        if (bytes > RuntimeBundleLimits::TotalBytes || actual[block.partitionId] > expected.value(block.partitionId))
            return fail(u"RUNTIME_BUNDLE_CAPACITY", error);
    }
    for (auto it = expected.cbegin(); it != expected.cend(); ++it)
        if (actual.value(it.key()) != it.value()) return fail(u"RUNTIME_BUNDLE_INCOMPLETE", error);
    return true;
}

int runtimeBundleActivationTimeoutMs(const RuntimeBundleManifest &manifest)
{
    constexpr int baselineMs = 120000;
    constexpr int maximumMs = 600000;
    if (!validateRuntimeBundleManifest(manifest)) return baselineMs;
    QSet<QString> channels;
    qint64 points = 0;
    for (const auto &partition : manifest.partitions) {
        channels.insert(partition.channelId);
        points += partition.pointCount;
    }
    // A bounded allowance for per-point initialization and serial channel GI;
    // this is a deadline, not a promise of readiness or permission to skip it.
    const qint64 deadline = baselineMs + points + qint64(channels.size()) * 2000;
    return int(std::min<qint64>(deadline, maximumMs));
}

QByteArray encodeRuntimeBundleManifest(const RuntimeBundleManifest &manifest)
{
    if (!validateRuntimeBundleManifest(manifest)) return {};
    QJsonArray partitions, blocks;
    for (const auto &partition : manifest.partitions)
        partitions.append(QJsonObject{{"partitionId", partition.partitionId}, {"channelId", partition.channelId},
                                      {"pointCount", int(partition.pointCount)}});
    for (const auto &block : manifest.blocks)
        blocks.append(QJsonObject{{"partitionId", block.partitionId}, {"sha256", QString::fromLatin1(block.sha256)},
                                 {"byteCount", int(block.byteCount)}, {"pointCount", int(block.pointCount)}});
    QJsonObject object{{"schemaVersion", manifest.schemaVersion}, {"mode", "realtimeOnly"},
        {"projectId", manifest.projectId}, {"revisionId", manifest.revisionId}, {"nodeId", manifest.nodeId},
        {"sourceRowVersion", QString::number(manifest.sourceRowVersion)},
        {"planSha256", QString::fromLatin1(manifest.planSha256)},
        {"partitions", partitions}, {"blocks", blocks}};
    if(!manifest.iec104ControlInventory.isEmpty())object.insert("iec104ControlInventory",manifest.iec104ControlInventory);
    const auto bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
    return bytes.size() <= RuntimeBundleLimits::ManifestBytes ? bytes : QByteArray{};
}

std::optional<RuntimeBundleManifest> decodeRuntimeBundleManifest(QByteArrayView bytes, QString *error)
{
    const auto invalid = [&]() -> std::optional<RuntimeBundleManifest> {
        fail(u"RUNTIME_BUNDLE_ENCODING_INVALID", error);
        return std::nullopt;
    };
    if (bytes.empty() || bytes.size() > RuntimeBundleLimits::ManifestBytes) return invalid();
    const auto document = QJsonDocument::fromJson(bytes.toByteArray());
    const auto object = document.object();
    QSet<QString> expected{"schemaVersion","mode","projectId","revisionId","nodeId","sourceRowVersion","planSha256","partitions","blocks"};
    if(object.contains("iec104ControlInventory"))expected.insert("iec104ControlInventory");
    if (!document.isObject() || !keys(object,expected)
        || (object["schemaVersion"] != QJsonValue(1) && object["schemaVersion"] != QJsonValue(2))
        || object["mode"] != QJsonValue("realtimeOnly") || !object["partitions"].isArray() || !object["blocks"].isArray())
        return invalid();
    RuntimeBundleManifest manifest;
    const auto inventory=object.value("iec104ControlInventory");
    if(!inventory.isUndefined()&&(!inventory.isObject()||inventory.toObject().isEmpty()))return invalid();
    manifest.iec104ControlInventory=inventory.toObject();
    manifest.schemaVersion = object["schemaVersion"].toInt();
    manifest.projectId = object["projectId"].toString();
    manifest.revisionId = object["revisionId"].toString();
    manifest.nodeId = object["nodeId"].toString();
    manifest.planSha256 = object["planSha256"].toString().toLatin1();
    bool numeric = false;
    manifest.sourceRowVersion = object["sourceRowVersion"].toString().toULongLong(&numeric);
    if (!numeric || QString::number(manifest.sourceRowVersion) != object["sourceRowVersion"].toString()) return invalid();
    const auto partitions = object["partitions"].toArray(), blocks = object["blocks"].toArray();
    if (partitions.size() > RuntimePartitionLimits::Partitions || blocks.size() > RuntimeBundleLimits::Blocks) return invalid();
    for (const auto &value : partitions) {
        const auto p = value.toObject();
        if (!value.isObject() || !keys(p, {"partitionId", "channelId", "pointCount"})
            || !number(p["pointCount"], manifest.schemaVersion == 2 ? RuntimePartitionLimits::ExtendedPointsPerPartition : RuntimePartitionLimits::PointsPerPartition)) return invalid();
        manifest.partitions.append({p["partitionId"].toString(), p["channelId"].toString(), p["pointCount"].toInt()});
    }
    for (const auto &value : blocks) {
        const auto b = value.toObject();
        if (!value.isObject() || !keys(b, {"partitionId", "sha256", "byteCount", "pointCount"})
            || !number(b["byteCount"], RuntimeBundleLimits::BlockBytes)
            || !number(b["pointCount"], RuntimePartitionLimits::ModelBlockPoints)) return invalid();
        manifest.blocks.append({b["partitionId"].toString(), b["sha256"].toString().toLatin1(),
                                b["byteCount"].toInt(), b["pointCount"].toInt()});
    }
    if (!validateRuntimeBundleManifest(manifest, error)) return std::nullopt;
    if (encodeRuntimeBundleManifest(manifest) != bytes) return invalid();
    return manifest;
}

bool validateRuntimeBundle(const RuntimeBundle &bundle, QString *error)
{
    if (!validateRuntimeBundleManifest(bundle.manifest, error)) return false;
    if (bundle.blocks.size() != bundle.manifest.blocks.size()) return fail(u"RUNTIME_BUNDLE_INCOMPLETE", error);
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i)
        if (bundle.blocks[i].size() != bundle.manifest.blocks[i].byteCount
            || digest(bundle.blocks[i]) != bundle.manifest.blocks[i].sha256)
            return fail(u"RUNTIME_BUNDLE_BLOCK_DIGEST", error);
    return true;
}

bool RuntimeBundleStaging::begin(RuntimeBundleManifest manifest, QString *error)
{
    if (m_manifest) return fail(u"RUNTIME_BUNDLE_STAGING_BUSY", error);
    if (!validateRuntimeBundleManifest(manifest, error)) return false;
    m_blocks.resize(manifest.blocks.size());
    m_manifest = std::move(manifest);
    return true;
}
bool RuntimeBundleStaging::accept(qsizetype index, QByteArray bytes, QString *error)
{
    if (!m_manifest || index < 0 || index >= m_blocks.size()) return fail(u"RUNTIME_BUNDLE_BLOCK_INDEX", error);
    const auto &expected = m_manifest->blocks[index];
    if (bytes.size() != expected.byteCount || digest(bytes) != expected.sha256)
        return fail(u"RUNTIME_BUNDLE_BLOCK_DIGEST", error);
    if (!m_blocks[index].isEmpty()) return m_blocks[index] == bytes || fail(u"RUNTIME_BUNDLE_BLOCK_CONFLICT", error);
    m_bytes += bytes.size();
    ++m_received;
    m_blocks[index] = std::move(bytes);
    return true;
}
bool RuntimeBundleStaging::complete() const { return m_manifest && m_received == m_blocks.size(); }
std::optional<RuntimeBundle> RuntimeBundleStaging::take()
{
    if (!complete()) return std::nullopt;
    RuntimeBundle bundle{std::move(*m_manifest), std::move(m_blocks)};
    clear();
    return bundle;
}
void RuntimeBundleStaging::clear()
{
    m_manifest.reset(); m_blocks.clear(); m_bytes = 0; m_received = 0;
}
} // namespace PowerComm::ForwardWire
