#include "forwardruntimehost.h"
#include "../application/iec61850resources.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <algorithm>

namespace PowerCommForwarder {

using namespace PowerComm::App;

AppStatus ForwardRuntimeHost::load(const QByteArray &projectJson,
                                   std::shared_ptr<EndpointFactory> factory, bool validationOnly)
{
    const auto decoded = ProjectModelJsonCodec::decode(projectJson);
    if (!decoded) return AppStatus::failure(decoded.error());
    if (decoded.value().schemaVersion != 6)
        return AppStatus::failure({AppErrorCode::InvalidProject,
                                   QStringLiteral("运行工程须为 schemaVersion=6"), {}, {}});
    QSet<QString> durableTargets;
    for (const auto &rule : decoded.value().forwardRules)
        if (rule.enabled && rule.sendPolicy.durable) durableTargets.insert(rule.targetChannelId.value);
    if (durableTargets.size()>256)
        return AppStatus::failure({AppErrorCode::InvalidProject,"持久转发最多256个目标通道",{}, {}});
    for (const auto &binding : decoded.value().bindings) {
        if (!binding.enabled) continue;
        const auto channel=std::find_if(decoded.value().channels.begin(),decoded.value().channels.end(),
            [&](const ChannelDefinition &c){return c.id==binding.channelId && c.enabled;});
        const auto *address=std::get_if<Iec61850Address>(&binding.address);
        if (channel==decoded.value().channels.end() || !address) continue;
        for (const auto &reference : {address->valueReference,address->qualityReference,address->timestampReference}) {
            if (reference.isEmpty()) continue;
            const auto fc=reference.section('$',1,1);
            if (fc!="ST" && fc!="MX")
                return AppStatus::failure({AppErrorCode::InvalidProject,
                    "IEC61850 数据接入仅支持 ST/MX 引用，不支持控制绑定",{{"bindingId",binding.id.value}}, {}});
        }
    }
    const auto resources = Iec61850Resources::resolve(QJsonDocument::fromJson(projectJson).object());
    if (!resources) return AppStatus::failure(resources.error());
    const auto dispatcher=m_runtime.setOutputDispatcher((m_queue || validationOnly)
        ? ProjectRuntime::OutputDispatcher([this](const ChannelId &channel,const PublishRequest &request) {
            return m_replay && !m_validationOnly ? m_replay->append(channel,request)
                : AppStatus::failure({AppErrorCode::InvalidState,"预检不执行持久转发",{}, {}});
        }) : ProjectRuntime::OutputDispatcher{});
    if (!dispatcher) return dispatcher;
    const auto loaded=m_runtime.load(decoded.value(), resources.value().resources, std::move(factory));
    if (!loaded) return loaded;
    m_resourceDirectory = resources.value().directory;
    m_replay.reset();m_validationOnly=validationOnly;
    if (m_queue && !validationOnly) {
        const auto canonical=QJsonDocument::fromJson(projectJson).toJson(QJsonDocument::Compact);
        m_replay=std::make_unique<ForwardReplay>(&m_runtime,m_queue,
            QString::fromLatin1(QCryptographicHash::hash(canonical,QCryptographicHash::Sha256).toHex()));
        QObject::connect(m_replay.get(),&ForwardReplay::failed,&m_runtime,[this](const QString &channel,const QString &message) {
            emit m_runtime.runtimeError({AppErrorCode::ResourceFailure,message,{{"channelId",channel}}, {}});
        });
    }
    return loaded;
}

AppStatus ForwardRuntimeHost::start()
{
    if(m_validationOnly)return AppStatus::failure({AppErrorCode::InvalidState,"仅预检工程不可运行",{}, {}});
    return m_runtime.start();
}

QJsonObject ForwardRuntimeHost::forwardQueueStatus() const {
    if(m_replay)return m_replay->status();
    auto result=m_queue?m_queue->status():QJsonObject{};
    result.insert("inFlight",0);result.insert("targets",QJsonArray{});
    result.insert("semantics","每目标FIFO；失败/崩溃重试可能重复；完成依据现有端点证据，非目标业务持久确认");return result;
}

AppStatus ForwardRuntimeHost::stop()
{
    return m_runtime.stop();
}

DurableForwardQueue::Protection ForwardRuntimeHost::forwardQueueProtection() const {
    return m_replay ? m_replay->protection() : DurableForwardQueue::Protection{};
}

} // namespace PowerCommForwarder
