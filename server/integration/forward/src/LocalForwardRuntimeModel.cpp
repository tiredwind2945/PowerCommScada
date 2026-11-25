#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "infrastructure/repositories/LocalForwardConfigStore.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::integration::forward_ {
namespace {
LocalForwardRuntimeModelResult fail(const QString &error) { return {{}, error}; }
bool hasText(const QJsonObject &row, const char *key) { return row.value(key).isString() && !row.value(key).toString().isEmpty(); }
bool hasNumber(const QJsonObject &row, const char *key) { return row.value(key).isDouble(); }
QString bindingId(const QString &pointId) {
    return QStringLiteral("local-input-") + QString::fromLatin1(QCryptographicHash::hash(pointId.toUtf8(), QCryptographicHash::Sha256).toHex().left(40));
}
}

LocalForwardRuntimeModelResult buildLocalForwardRuntimeModel(const QJsonObject &configuration) {
    const auto checked = PowerCommForwarder::LocalForwardConfigStore::validate(configuration);
    if (!checked.ok()) return fail(checked.error);
    const auto config = checked.snapshot.configuration;
    RuntimeModelSource source; source.projectId = "local-project"; source.isolateChannelFailures = true;
    QHash<QString, bool> channels;
    for (const auto &value : config.value("channels").toArray()) {
        const auto row = value.toObject();
        if(row.contains("pointTable")){
            QString error;if(!validateLocalForwardPointTable(row.value("id").toString(),row.value("pointTable").toObject(),&error))return fail(error);
        }
        if (row.value("protocol") != "iec104" || !hasText(row,"name") || !hasText(row,"address")
            || !hasNumber(row,"port") || !hasNumber(row,"commonAddress")) return fail("LOCAL_CHANNEL_INVALID");
        RuntimeIec104ChannelSource channel;
        channel.channelId = row.value("id").toString(); channel.nodeId = "local-node";
        channel.name = row.value("name").toString(); channel.protocolId = "iec104";
        channel.acquisitionRole = true; channel.enabled = row.value("enabled").toBool(true); channel.configured = true;
        channel.remoteAddress = row.value("address").toString(); channel.localAddress = row.value("localAddress").toString();
        channel.port = quint16(row.value("port").toInt()); channel.commonAddress = quint16(row.value("commonAddress").toInt());
        channel.stationTimeZone = row.value("timeZone").toString("UTC");
        channel.autoReconnect = row.value("autoReconnect").toBool(true);
        channel.reconnectIntervalMs = row.value("reconnectIntervalMs").toInt(20000);
        channel.automaticGeneralInterrogation = row.value("automaticGeneralInterrogation").toBool(true);
        channels.insert(channel.channelId, channel.enabled); source.channels.append(std::move(channel));
    }
    for (const auto &value : config.value("points").toArray()) {
        const auto row = value.toObject();
        if (!hasText(row,"name") || !hasNumber(row,"address") || !hasNumber(row,"typeId")
            || row.value("scale").toDouble(1.0) != 1.0 || row.value("offset").toDouble(0.0) != 0.0)
            return fail("LOCAL_POINT_INVALID");
        RuntimePointSource point; point.pointId = row.value("id").toString(); point.name = row.value("name").toString();
        point.unit = row.value("unit").toString(); const auto type = row.value("type").toString();
        if (type == "single_point") point.type = RuntimePointType::SinglePoint;
        else if (type == "double_point") point.type = RuntimePointType::DoublePoint;
        else if (type == "analog") point.type = RuntimePointType::Analog;
        else if (type == "counter") point.type = RuntimePointType::Counter;
        else return fail("LOCAL_POINT_TYPE_UNSUPPORTED");
        const auto channelId = row.value("channelId").toString();
        point.inputs.append({bindingId(point.pointId), channelId, quint32(row.value("address").toInt()),
            quint8(row.value("typeId").toInt()), row.value("enabled").toBool(true) && channels.value(channelId)});
        source.points.append(std::move(point));
    }
    QJsonArray destinations, mappings;
    QHash<QString, QString> destinationProtocols;
    QHash<QString, QString> destinationProfiles;
    for (const auto &value : config.value("destinations").toArray()) {
        const auto row = value.toObject();
        const auto protocol = row.value("protocol").toString();
        if ((protocol != "iec104Server" && protocol != "modbusTcpServer" && protocol != "udpSender")
            || !hasText(row,"name") || !hasText(row,"address") || !hasNumber(row,"port")) return fail("LOCAL_DESTINATION_INVALID");
        QSet<QString> allowed{"id","name","enabled","protocol","address","port","sendMode","deadband","intervalMs","qualityLossPolicy"};
        if (protocol == "iec104Server") allowed.unite({"commonAddress","maximumConnections","independentSessions","interrogationEnabled","timeZone","allowedClientAddresses"});
        else if (protocol == "modbusTcpServer") allowed.unite({"defaultUnitId","maximumConnections"});
        else allowed.unite({"localAddress","localPort","payloadProfileId","maximumDatagramBytes","batchWindowMs","maximumPointsPerBatch","ackMode","ackTimeoutMs","maximumRetries","maximumPendingBatches","stationId","timestampZone","missingSourceTime"});
        for (auto it = row.begin(); it != row.end(); ++it) if (!allowed.contains(it.key())) return fail("LOCAL_DESTINATION_FIELD_UNSUPPORTED");
        if (protocol == "iec104Server" && !hasNumber(row,"commonAddress")) return fail("LOCAL_DESTINATION_INVALID");
        const QJsonObject policy{{"mode",row.value("sendMode").toString("onChange")},
            {"deadband",row.value("deadband").toDouble(0)}, {"intervalMs",row.value("intervalMs").toInt(1000)}, {"durable",false}};
        QJsonObject settings;
        if (protocol == "iec104Server") { settings = {{"listenAddress",row.value("address")}, {"port",row.value("port")},
            {"commonAddress",row.value("commonAddress")}, {"maximumConnections",row.value("maximumConnections").toInt(4)},
            {"independentSessions",row.value("independentSessions").toBool(false)}, {"interrogationEnabled",row.value("interrogationEnabled").toBool(true)},
            {"clockSynchronizationEnabled",false}, {"stationTimeZone",row.value("timeZone").toString("UTC")}};
        if (row.contains("allowedClientAddresses")) settings.insert("allowedClientAddresses",row.value("allowedClientAddresses")); }
        else if (protocol == "modbusTcpServer") settings = {{"listenAddress",row.value("address")}, {"port",row.value("port")},
            {"defaultUnitId",row.value("defaultUnitId").toInt(1)}, {"maximumConnections",row.value("maximumConnections").toInt(16)}, {"writePolicy","reject"}};
        else {
            const auto ackMode = row.value("ackMode").toString("none");
            if (ackMode != "none" && ackMode != "required") return fail("LOCAL_UDP_ACK_INVALID");
            if (row.value("payloadProfileId").toString("powercomm.point.v1") != "ev8000.point.v1"
                && (row.contains("stationId") || row.contains("timestampZone") || row.contains("missingSourceTime")))
                return fail("LOCAL_UDP_PROFILE_FIELDS_INVALID");
            settings = {{"remoteAddress",row.value("address")}, {"remotePort",row.value("port")},
                {"localAddress",row.value("localAddress").toString("0.0.0.0")}, {"localPort",row.value("localPort").toInt(0)},
                {"payloadProfileId",row.value("payloadProfileId").toString("powercomm.point.v1")},
                {"maximumDatagramBytes",row.value("maximumDatagramBytes").toInt(1400)}, {"batchWindowMs",row.value("batchWindowMs").toInt(5)},
                {"maximumPointsPerBatch",row.value("maximumPointsPerBatch").toInt(64)}, {"ackMode",row.value("ackMode").toString("none")},
                {"ackTimeoutMs",row.value("ackTimeoutMs").toInt(1000)}, {"maximumRetries",row.value("maximumRetries").toInt(2)},
                {"maximumPendingBatches",row.value("maximumPendingBatches").toInt(256)}};
            for (const auto *key : {"stationId","timestampZone","missingSourceTime"}) if (row.contains(key)) settings.insert(key,row.value(key));
        }
        const auto quality = row.value("qualityLossPolicy").toString("reject");
        if (quality != "reject" && quality != "allowWithDiagnostic") return fail("LOCAL_QUALITY_POLICY_INVALID");
        QJsonObject destination{{"destinationId",row.value("id")},{"name",row.value("name")}, {"nodeId","local-node"},
            {"enabled",row.value("enabled").toBool(true)},{"protocol",protocol},{"qualityLossPolicy",quality},{"sendPolicy",policy}};
        destination.insert(protocol,settings); destinations.append(destination);
        destinationProtocols.insert(row.value("id").toString(),protocol);
        destinationProfiles.insert(row.value("id").toString(),row.value("payloadProfileId").toString("powercomm.point.v1"));
    }
    for (const auto &value : config.value("mappings").toArray()) {
        const auto row = value.toObject();
        const auto protocol = destinationProtocols.value(row.value("destinationId").toString());
        QSet<QString> allowed{"id","pointId","destinationId","enabled","operation","scale","offset"};
        if (protocol == "iec104Server") allowed.unite({"address","typeId"});
        else if (protocol == "modbusTcpServer") allowed.unite({"address","unitId","table","valueEncoding","registerCount","wordOrder","byteOrder"});
        else if (protocol == "udpSender") allowed.unite({"key","monitorIndex"});
        else return fail("LOCAL_MAPPING_INVALID");
        for (auto it = row.begin(); it != row.end(); ++it) if (!allowed.contains(it.key())) return fail("LOCAL_MAPPING_FIELD_UNSUPPORTED");
        if ((protocol == "iec104Server" && (!hasNumber(row,"address") || !hasNumber(row,"typeId")))
            || (protocol == "modbusTcpServer" && (!hasNumber(row,"address") || !hasText(row,"table") || !hasText(row,"valueEncoding")))
            || (protocol == "udpSender" && !hasText(row,"key"))) return fail("LOCAL_MAPPING_INVALID");
        if (protocol == "modbusTcpServer") {
            const auto word = row.value("wordOrder").toString("mostSignificantFirst");
            const auto byte = row.value("byteOrder").toString("bigEndian");
            if (row.value("address").toDouble() > 65535 || row.value("registerCount").toDouble(1) > 65535
                || (word != "mostSignificantFirst" && word != "leastSignificantFirst")
                || (byte != "bigEndian" && byte != "littleEndian")) return fail("LOCAL_MODBUS_ADDRESS_INVALID");
        }
        if (protocol == "udpSender" && row.contains("monitorIndex")
            && destinationProfiles.value(row.value("destinationId").toString()) != "ev8000.point.v1")
            return fail("LOCAL_UDP_PROFILE_FIELDS_INVALID");
        const auto operation = row.value("operation").toString("direct");
        if (operation != "scaleOffset" && (row.value("scale").toDouble(1) != 1 || row.value("offset").toDouble(0) != 0))
            return fail("LOCAL_MAPPING_TRANSFORM_INVALID");
        QJsonObject projected{{"mappingId",row.value("id")},{"destinationId",row.value("destinationId")},
            {"sourcePointId",row.value("pointId")},{"sourceKind","acquired"},{"enabled",row.value("enabled").toBool(true)},
            {"operation",operation},{"scale",row.value("scale").toDouble(1)},
            {"offset",row.value("offset").toDouble(0)}};
        if (protocol == "iec104Server") projected.insert("iec104Address",QJsonObject{{"ioa",row.value("address")},{"typeId",row.value("typeId")}});
        else if (protocol == "modbusTcpServer") projected.insert("modbusAddress",QJsonObject{{"unitId",row.value("unitId").toInt(1)},
            {"offset",row.value("address")},{"table",row.value("table")},{"valueEncoding",row.value("valueEncoding")},
            {"registerCount",row.value("registerCount").toInt(1)},{"wordOrder",row.value("wordOrder").toString("mostSignificantFirst")},
            {"byteOrder",row.value("byteOrder").toString("bigEndian")}});
        else { QJsonObject address{{"key",row.value("key")}}; if (row.contains("monitorIndex")) address.insert("monitorIndex",row.value("monitorIndex")); projected.insert("udpAddress",address); }
        mappings.append(projected);
    }
    source.forwardingConfigurationJson = QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId",source.projectId},
        {"destinations",destinations},{"mappings",mappings}}).toJson(QJsonDocument::Compact);
    const auto result = FrameworkAppRuntimeModelBuilder{}.build(source);
    return result.valid() ? LocalForwardRuntimeModelResult{result.modelJson,{}} : fail(result.diagnosticCode);
}
}
