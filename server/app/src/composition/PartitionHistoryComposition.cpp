#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/app/PartitionHistoryComposition.h"
#include "powercommscada/history/HistoryBatchProcessor.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include <QThreadStorage>
#include <QDeadlineTimer>
#include <QDebug>

namespace powercommscada::app {
namespace {
struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.detach(); password.fill(QChar{}); }
};
bool connection(const AppConfig::IdentitySettings &settings,
                const std::shared_ptr<const ISecretProvider> &secrets, Connection &out) {
    if (!settings.enabled || !secrets) return false;
    if (!settings.mysql.allowEmptyPassword) {
        auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded()) return false;
        out.password = QString::fromUtf8(secret.value->bytes());
    }
    out.config.host=settings.mysql.host; out.config.port=settings.mysql.port;
    out.config.databaseName=settings.mysql.databaseName; out.config.username=settings.mysql.username;
    out.config.connectOptions=settings.mysql.connectOptions;
    return true;
}
struct Partition {
    QHash<QString, history::HistoryRecordPolicy> policies;
    history::HistoryBatchProcessor processor{nullptr, history::HistoryRecordSelector::MaximumConfiguredTrackedPoints};
};
struct State {
    QString project, revision, node;
    QHash<QString, std::shared_ptr<Partition>> partitions;
    // SQL ownership stays with the decoder thread; retire/stop never destroys
    // its connection from the assembly or TLS thread.
    QThreadStorage<persistence::mysql::MySqlHistorySampleRepository *> repositories;
};
}
ForwardIngress::PartitionHistoryFactory createMySqlPartitionHistoryFactory(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets,
    std::shared_ptr<PartitionHistoryMetrics> metrics) {
    return [settings,secrets,metrics](const PowerComm::ForwardWire::RuntimePartitionPlan &plan)
        -> std::optional<integration::forward_::PartitionFrameReceiver::DeltaConsumer> {
        if (!PowerComm::ForwardWire::validateRuntimePartitionPlan(plan)) return std::nullopt;
        Connection conn;
        if (!connection(settings,secrets,conn)) return std::nullopt;
        auto points=persistence::mysql::MySqlLogicalPointRepository::connect(conn.config,conn.password);
        if (!points) return std::nullopt;
        const auto historyEnabled=points.value()->historyRecordingEnabled(plan.revisionId);
        if (!historyEnabled) return std::nullopt;
        std::optional<QJsonObject> mmsOrigins;
        const auto central=points.value()->centralHistoryRevision(plan.revisionId);
        if (!central) return std::nullopt;
        auto state=std::make_shared<State>();
        state->project=plan.projectId;state->revision=plan.revisionId;state->node=plan.nodeId;
        struct Ref { QString partition, channel, binding; };
        QHash<QString,Ref> refs;
        for (const auto &partition:plan.partitions) {
            state->partitions.insert(partition.partitionId,std::make_shared<Partition>());
            for (const auto &point:partition.points)
                refs.insert(point.pointId,{partition.partitionId,partition.channelId,point.bindingId});
        }
        QString after=QStringLiteral(""); qsizetype count=0;QDeadlineTimer deadline(30000);
        while (true) {
            if (deadline.hasExpired()) return std::nullopt;
            auto page=points.value()->list(plan.revisionId,after,{},100);
            if (!page) return std::nullopt;
            for (const auto &point:page.value()) {
                if (++count>100000 || point.projectId!=plan.projectId) return std::nullopt;
                after=point.pointId;
                const auto ref=refs.find(point.pointId);
                // Other nodes share this immutable project revision but have their own plan.
                if (ref==refs.end()) continue;
                if(point.iec104Inputs.isEmpty()){
                    if(!mmsOrigins){
                        auto origins=points.value()->mmsEngineeringOrigins(plan.revisionId);
                        if(!origins)return std::nullopt;
                        mmsOrigins=std::move(origins.value());
                    }
                    const auto origin=mmsOrigins->value(point.pointId).toObject();
                    if(origin["channelId"]!=ref->channel || project::sclBindingId(point.pointId)!=ref->binding)return std::nullopt;
                } else {
                    if(point.iec104Inputs.size()!=1)return std::nullopt;
                    const auto &input=point.iec104Inputs.first();
                    if(!input.enabled||input.bindingId!=ref->binding||input.channelId!=ref->channel)return std::nullopt;
                }
                if (historyEnabled.value() && point.historyPolicy) {
                    if (!history::validateHistoryRecordPolicy(*point.historyPolicy))return std::nullopt;
                    auto policy=*point.historyPolicy;
                    if(central.value())policy.inputSource=history::HistoryInputSource::Realtime;
                    if(policy.inputSource==history::HistoryInputSource::Realtime)state->partitions.value(ref->partition)->policies.insert(point.pointId,policy);
                }
                refs.erase(ref);
            }
            if (page.value().size()<100) break;
        }
        if (!refs.isEmpty()) return std::nullopt;
        return integration::forward_::PartitionFrameReceiver::DeltaConsumer{
            [state,settings,secrets,metrics](QStringView partitionId,const realtime::PointPartitionBatch &batch) {
                const auto partition=state->partitions.value(partitionId.toString());
                if (!partition || batch.identity.projectId!=state->project
                    || batch.identity.nodeId!=state->node || batch.identity.configRevision!=state->revision) return false;
                if (partition->policies.isEmpty()) return true;
                auto fail=[&] { ++metrics->failures;state->repositories.setLocalData(nullptr);return false; };
                if (!state->repositories.hasLocalData()) {
                    Connection conn;if (!connection(settings,secrets,conn)) return fail();
                    auto repository=persistence::mysql::MySqlHistorySampleRepository::connect(conn.config,conn.password);
                    if (!repository) return fail();
                    state->repositories.setLocalData(repository.takeValue().release());
                }
                auto result=partition->processor.process(batch,partition->policies,state->repositories.localData());
                if (!result) {
                    qWarning().noquote()<<"PARTITION_HISTORY_REJECTED"<<state->node<<partitionId<<result.error().diagnosticCode;
                    return fail();
                }
                ++metrics->batches;metrics->samples+=quint64(result.value());return true;
            }};
    };
}
}
