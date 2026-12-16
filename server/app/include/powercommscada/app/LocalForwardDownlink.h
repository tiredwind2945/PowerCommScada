#pragma once
#include "powercommscada/control/ControlService.h"
#include <QObject>
#include <memory>

namespace PowerComm::App { class ProjectRuntime; }

namespace powercommscada::app {
// In-process isolated composition. Uses the existing runtime and device
// journal, never starts a second acquisition session. Construction alone
// neither starts the executor nor changes any listener.
class LocalForwardDownlink final : public QObject {
public:
    struct LiveContext {
        QString configRevision, sourceGeneration, streamEpoch;
        QByteArray acquisitionDigest;
        quint64 routeGeneration=0, executionGeneration=0;
    };
    using ContextProvider=std::function<std::optional<LiveContext>(const control::ControlCommand &)>;
    using Receipt=std::function<void(const control::ControlCommand &,control::ControlStatus)>;
    using TransportGuard=std::function<std::function<bool()>(const control::ControlCommand &)>;
    enum class Policy { IndependentlyApproved, LoopbackRelay };
    LocalForwardDownlink(PowerComm::App::ProjectRuntime &,control::IControlRepository &,
        control::ControlService &,QString nodeJournal,ContextProvider,Receipt,bool enabled=false,Policy policy=Policy::IndependentlyApproved,
        TransportGuard transportGuard={});
    ~LocalForwardDownlink() override;
    bool start(QStringView project,QStringView revision,QStringView sourceGeneration,quint64 executionGeneration);
    std::optional<control::ControlRuntimeState> runtimeState(QStringView project,const control::ControlTarget &) const;
    bool ready() const;
    void stop();
    control::ControlDispatchOutcome enqueue(const control::ControlCommand &);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
