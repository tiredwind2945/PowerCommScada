#include "powercommscada/integration/forward/LocalRuntimeClient.h"
#include <powercomm/forwardwire/LocalRuntimeModelTransfer.h>

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QDateTime>
#include <QSet>
#include <QUuid>
#include <limits>

namespace powercommscada::integration::forward_ {
using namespace PowerComm::ForwardWire;
namespace {
constexpr int NormalTimeoutMs = 5000, LifecycleTimeoutMs = 120000, ValidationTimeoutMs = 180000;
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
bool digest(const QString &text) {
    if (text.size() != 64) return false;
    for (const auto c : text) if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'))) return false;
    return true;
}
}
LocalRuntimeClient::LocalRuntimeClient(QString path) : m_path(std::move(path)), m_clientId(uuid()) {}
bool LocalRuntimeClient::connectToRuntime(QString *error) {
    disconnect(); m_reader = {};
    m_socket.connectToServer(m_path);
    if (!m_socket.waitForConnected(NormalTimeoutMs)) { if (error) *error = "local runtime connection failed"; return false; }
    return true;
}
void LocalRuntimeClient::disconnect() { m_socket.abort(); m_runtimeId.clear(); }
LocalRuntimeClient::Result LocalRuntimeClient::uncertain(const QString &code) {
    disconnect(); return {false,true,code,{},{},{},0};
}
LocalRuntimeClient::Result LocalRuntimeClient::request(QJsonObject body, int timeoutMs) {
    if (m_socket.state() != QLocalSocket::ConnectedState) return uncertain("RUNTIME_DISCONNECTED");
    const QString id = uuid(), command = body.value("type").toString();
    body.insert("schemaVersion",1); body.insert("requestId",id); body.insert("instanceId",m_clientId);
    const auto frame = LocalRuntimeFrame::encode(body);
    if (frame.isEmpty()) return {false,false,"REQUEST_INVALID",{},{},{},0};
    if (m_socket.write(frame) != frame.size()) return uncertain("SEND_FAILED");
    QElapsedTimer deadline; deadline.start();
    while (m_socket.bytesToWrite() > 0) {
        const auto left = timeoutMs - deadline.elapsed();
        if (left <= 0 || (!m_socket.waitForBytesWritten(int(left)) && m_socket.bytesToWrite() > 0)) return uncertain("SEND_UNKNOWN");
    }
    QJsonObject message;
    while (deadline.elapsed() < timeoutMs) {
        if (!m_socket.bytesAvailable() && !m_socket.waitForReadyRead(int(timeoutMs - deadline.elapsed())))
            return uncertain("RESPONSE_UNKNOWN");
        const auto bytes = m_socket.read(qMin<qint64>(m_socket.bytesAvailable(),64*1024));
        if (bytes.isEmpty()) return uncertain("RESPONSE_UNKNOWN");
        qsizetype pos = 0;
        while (pos < bytes.size()) {
            qsizetype used = 0; const auto state = m_reader.feed(QByteArrayView(bytes).sliced(pos),&used); pos += used;
            if (!used || state == LocalRuntimeFrameReader::Status::Invalid) return uncertain("RESPONSE_INVALID");
            if (state == LocalRuntimeFrameReader::Status::Ready) {
                if (pos != bytes.size() || m_socket.bytesAvailable()) return uncertain("RESPONSE_UNEXPECTED");
                message = m_reader.take(); break;
            }
        }
        if (!message.isEmpty()) break;
    }
    QSet<QString> expected{"schemaVersion","type","requestId","instanceId","command","ok","code","state","generation","configSha256","error"};
    if (command=="readPoints" || command=="readChanges" || command=="readSoe") expected.unite({"points","streamEpoch","nextSequence","droppedEvents"});
    if (command=="readChannels") expected.insert("channels");
    if (command=="controlPreflight") expected.insert("controlContext");
    if (command=="status") {
        expected.unite({"soeRetained","soeDropped","pointDropped","soeRejected","soeEpoch","soeFirst","soeNext"});
        if (message.contains("soeContinuity")) expected.insert("soeContinuity");
    }
    const auto keys = message.keys(); const auto generationValue = message.value("generation");
    bool parsed = false; const auto gen = generationValue.toString().toLongLong(&parsed);
    static const QSet<QString> states{"stopped","starting","running","degraded","stopping","error"};
    if (QSet<QString>(keys.begin(),keys.end()) != expected || message.value("type") != "result"
        || message.value("requestId") != id || message.value("command") != command
        || !message.value("ok").isBool() || !message.value("code").isString() || !message.value("state").isString()
        || !message.value("instanceId").isString() || !message.value("configSha256").isString()
        || !message.value("error").isString() || message.value("error").toString().size() > 512
        || !generationValue.isString() || !parsed || gen < 0 || QString::number(gen) != generationValue.toString()
        || !states.contains(message.value("state").toString())
        || (gen == 0 ? !message.value("configSha256").toString().isEmpty() : !digest(message.value("configSha256").toString()))
        || ((command=="readPoints" || command=="readChanges" || command=="readSoe") && (!message.value("points").isArray() || message.value("points").toArray().size()>256))
        || (command=="readChannels" && (!message.value("channels").isArray() || message.value("channels").toArray().size()>256)))
        return uncertain("RESPONSE_INVALID");
    const auto instance = message.value("instanceId").toString();
    if (!m_runtimeId.isEmpty() && m_runtimeId != instance) return uncertain("RUNTIME_INSTANCE_CHANGED");
    m_runtimeId = instance;
    Result result{message.value("ok").toBool(),false,message.value("code").toString(),message.value("state").toString(),
        instance,message.value("configSha256").toString(),gen,message.value("error").toString(),message.value("points").toArray()};
    if (command=="readPoints" || command=="readChanges" || command=="readSoe") {
        const auto next=message.value("nextSequence").toString(), dropped=message.value("droppedEvents").toString();
        bool nextOk=false, droppedOk=false; result.nextSequence=next.toULongLong(&nextOk); result.droppedEvents=dropped.toULongLong(&droppedOk);
        result.streamEpoch=message.value("streamEpoch").toString();
        if (!message.value("streamEpoch").isString() || result.streamEpoch.isEmpty() || result.streamEpoch.size()>64
            || !message.value("nextSequence").isString() || !nextOk || result.nextSequence==0 || QString::number(result.nextSequence)!=next
            || !message.value("droppedEvents").isString() || !droppedOk || QString::number(result.droppedEvents)!=dropped)
            return uncertain("RESPONSE_INVALID");
    }
    if (command=="readChannels") result.channels=message.value("channels").toArray();
    if (command=="controlPreflight") {
        if (!message.value("controlContext").isObject()) return uncertain("RESPONSE_INVALID");
        result.controlContext=message.value("controlContext").toObject();
    }
    if (command=="status") {
        const auto parseCounter=[&](const char *key,quint64 *target) {
            const auto value=message.value(key); const auto text=value.toString(); bool okay=false;
            *target=text.toULongLong(&okay); return value.isString() && okay && QString::number(*target)==text;
        };
        if (!parseCounter("soeRetained",&result.soeRetained) || !parseCounter("soeDropped",&result.soeDropped)
            || !parseCounter("pointDropped",&result.pointDropped) || !parseCounter("soeRejected",&result.soeRejected) || !parseCounter("soeFirst",&result.soeFirst)
            || !parseCounter("soeNext",&result.soeNext) || !message.value("soeEpoch").isString()
            || message.value("soeEpoch").toString().isEmpty() || message.value("soeEpoch").toString().size()>64
            || result.soeRetained>100000 || !result.soeFirst || result.soeFirst>result.soeNext
            || result.soeNext-result.soeFirst!=result.soeRetained) return uncertain("RESPONSE_INVALID");
        result.soeEpoch=message.value("soeEpoch").toString();
        const auto continuity=message.value("soeContinuity");
        if (!continuity.isUndefined()) {
            const auto diagnostics=continuity.toObject();
            const auto date=[](const QJsonValue &value) {
                return value.isNull() || (value.isString() && value.toString().size()==24
                    && value.toString().endsWith(u'Z') && QDateTime::fromString(value.toString(),Qt::ISODateWithMs).isValid());
            };
            if (diagnostics.size()!=5 || !diagnostics["storageReady"].isBool() || !diagnostics["uncleanShutdown"].isBool()
                || !date(diagnostics["oldestRetainedAt"]) || !date(diagnostics["newestRetainedAt"])
                || !diagnostics["channels"].isArray() || diagnostics["channels"].toArray().size()>200)
                return uncertain("RESPONSE_INVALID");
            for (const auto &item : diagnostics["channels"].toArray()) {
                const auto row=item.toObject();
                if (row.size()!=4 || (row["kind"]!="source" && row["kind"]!="receiver")
                    || !row["name"].isString() || row["name"].toString().size()>80
                    || !date(row["interruptedAt"]) || !date(row["resumedAt"]))
                    return uncertain("RESPONSE_INVALID");
            }
            result.soeContinuity=diagnostics;
        }
    }
    return result;
}
LocalRuntimeClient::Result LocalRuntimeClient::status() { return request({{"type","status"}},NormalTimeoutMs); }
LocalRuntimeClient::Result LocalRuntimeClient::stop() { return request({{"type","stop"}},LifecycleTimeoutMs); }
LocalRuntimeClient::Result LocalRuntimeClient::activate(qint64 gen, const QByteArray &hash) {
    // Loading a large model and starting its channels can take much longer
    // than a status request; expiry still means unknown, never retry activate.
    return request({{"type","activate"},{"generation",QString::number(gen)},{"configSha256",QString::fromLatin1(hash)}},LifecycleTimeoutMs);
}
LocalRuntimeClient::Result LocalRuntimeClient::reloadControl(qint64 gen,const QByteArray &hash,qint64 routeGeneration){
    return request({{"type","reloadControl"},{"generation",QString::number(gen)},
        {"configSha256",QString::fromLatin1(hash)},{"routeGeneration",QString::number(routeGeneration)}},NormalTimeoutMs);
}
LocalRuntimeClient::Result LocalRuntimeClient::readPoints(const QStringList &pointIds) {
    if (pointIds.isEmpty() || pointIds.size()>256 || QSet<QString>(pointIds.begin(),pointIds.end()).size()!=pointIds.size())
        return {false,false,"REQUEST_INVALID"};
    for (const auto &id : pointIds) if (id.isEmpty() || id.size()>128) return {false,false,"REQUEST_INVALID"};
    auto result=request({{"type","readPoints"},{"pointIds",QJsonArray::fromStringList(pointIds)}},NormalTimeoutMs);
    if (!result.ok) return result;
    if (result.points.size()!=pointIds.size()) return uncertain("RESPONSE_INVALID");
    for (int i=0;i<pointIds.size();++i) {
        const auto item=result.points[i].toObject();
        if (item.size()!=2 || item.value("id")!=pointIds[i] || (!item.value("current").isNull() && !item.value("current").isObject()))
            return uncertain("RESPONSE_INVALID");
    }
    return result;
}
LocalRuntimeClient::Result LocalRuntimeClient::readChanges(const QString &epoch,quint64 after) {
    return readJournal("readChanges",epoch,after);
}
LocalRuntimeClient::Result LocalRuntimeClient::readSoe(const QString &epoch,quint64 after) {
    return readJournal("readSoe",epoch,after);
}
LocalRuntimeClient::Result LocalRuntimeClient::readJournal(const QString &type,const QString &epoch,quint64 after) {
    if (epoch.isEmpty() || epoch.size()>64) return {false,false,"REQUEST_INVALID"};
    auto result=request({{"type",type},{"streamEpoch",epoch},{"afterSequence",QString::number(after)}},NormalTimeoutMs);
    if (!result.ok) return result;
    quint64 expected=after;
    for (const auto &entry : result.points) {
        const auto item=entry.toObject(); bool ok=false; const auto text=item.value("sequence").toString(); const auto sequence=text.toULongLong(&ok);
        if (expected==std::numeric_limits<quint64>::max() || item.size()!=3 || !item.value("id").isString()
            || item.value("id").toString().isEmpty() || item.value("id").toString().size()>128
            || (!item.value("current").isNull() && !item.value("current").isObject())
            || !item.value("sequence").isString() || !ok || QString::number(sequence)!=text || sequence!=++expected
            || sequence>=result.nextSequence) return uncertain("RESPONSE_INVALID");
    }
    return result;
}
LocalRuntimeClient::Result LocalRuntimeClient::readChannels(const QStringList &ids) {
    if (ids.isEmpty() || ids.size()>256 || QSet<QString>(ids.begin(),ids.end()).size()!=ids.size()) return {false,false,"REQUEST_INVALID"};
    for (const auto &id : ids) if (id.isEmpty() || id.size()>128) return {false,false,"REQUEST_INVALID"};
    auto result=request({{"type","readChannels"},{"channelIds",QJsonArray::fromStringList(ids)}},NormalTimeoutMs);
    if (!result.ok) return result;
    if (result.channels.size()!=ids.size()) return uncertain("RESPONSE_INVALID");
    static const QSet<QString> states{"stopped","starting","connecting","initializing","running","disconnected","stopping","error","unavailable"};
    for (int i=0;i<ids.size();++i) {
        const auto row=result.channels[i].toObject();
        if (row.size()!=2 || row.value("id")!=ids[i] || !row.value("state").isString() || !states.contains(row.value("state").toString()))
            return uncertain("RESPONSE_INVALID");
    }
    return result;
}
LocalRuntimeClient::Result LocalRuntimeClient::readControlPreflight(qint64 gen,QByteArrayView hash,
    QStringView channel,QStringView point,QStringView binding,quint16 commonAddress) {
    const auto validId=[](QStringView value) {
        if(value.isEmpty()||value.size()>128)return false;
        const auto plain=[](QChar c){return (c>=u'a'&&c<=u'z')||(c>=u'A'&&c<=u'Z')||(c>=u'0'&&c<=u'9');};
        if(!plain(value.front()))return false;
        for(const auto c:value)if(!plain(c)&&c!=u'_'&&c!=u'-'&&c!=u'.'&&c!=u':')return false;
        return true;
    };
    const auto hashText=QString::fromLatin1(hash.data(),hash.size());
    if(gen<=0||!commonAddress||!digest(hashText)||!validId(channel)||!validId(point)||!validId(binding))
        return {false,false,"REQUEST_INVALID"};
    auto result=request({{"type","controlPreflight"},{"generation",QString::number(gen)},{"configSha256",hashText},
        {"channelId",channel.toString()},{"pointId",point.toString()},{"bindingId",binding.toString()},
        {"commonAddress",commonAddress}},NormalTimeoutMs);
    if(!result.ok){
        if(!result.controlContext.isEmpty())return uncertain("RESPONSE_INVALID");
        return result;
    }
    const auto &c=result.controlContext;
    const auto liveGen=c["channelGeneration"].toString();
    bool parsed=false;const auto channelGen=liveGen.toULongLong(&parsed);
    const auto rawUtc=c["observedAtUtc"].toString();
    const auto utc=QDateTime::fromString(rawUtc,Qt::ISODateWithMs);
    const auto age=utc.msecsTo(QDateTime::currentDateTimeUtc());
    if(result.code!="CONTROL_CONTEXT_VERIFIED"||result.state!="running"||result.generation!=gen||result.configSha256!=hashText
        ||c.size()!=8||c["channelId"]!=channel.toString()||c["pointId"]!=point.toString()||c["bindingId"]!=binding.toString()
        ||!parsed||!channelGen||liveGen!=QString::number(channelGen)||!c["channelGeneration"].isString()
        ||c["observationGeneration"]!=liveGen||!validId(c["streamEpoch"].toString())
        ||!utc.isValid()||utc.toUTC().toString(Qt::ISODateWithMs)!=rawUtc||age<0||age>30000
        ||c["executionSupported"]!=QJsonValue(false))return uncertain("RESPONSE_INVALID");
    return result;
}
LocalRuntimeClient::Result LocalRuntimeClient::prepare(qint64 gen, const QByteArray &hash, const QByteArray &model) {
    if (gen <= 0 || model.isEmpty() || model.size() > LocalRuntimeModelTransfer::MaximumModelBytes)
        return {false,false,"PREPARE_INVALID",{},{},{},0};
    const auto transfer = uuid();
    const auto modelHash = QCryptographicHash::hash(model,QCryptographicHash::Sha256).toHex();
    auto result = request({{"type","prepareBegin"},{"transferId",transfer},{"generation",QString::number(gen)},
        {"configSha256",QString::fromLatin1(hash)},{"modelSha256",QString::fromLatin1(modelHash)},{"totalBytes",model.size()}},NormalTimeoutMs);
    if (!result.ok) return result;
    for (qsizetype offset=0; offset<model.size();) {
        const auto size = qMin(LocalRuntimeModelTransfer::MaximumChunkBytes,model.size()-offset);
        const auto data = QByteArrayView(model).sliced(offset,size).toByteArray().toBase64();
        result = request({{"type","prepareChunk"},{"transferId",transfer},{"offset",double(offset)},{"data",QString::fromLatin1(data)}},NormalTimeoutMs);
        if (!result.ok) return result;
        offset += size;
    }
    return request({{"type","prepareEnd"},{"transferId",transfer}},ValidationTimeoutMs);
}
}
