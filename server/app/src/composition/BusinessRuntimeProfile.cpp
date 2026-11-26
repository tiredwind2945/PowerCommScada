#include "powercommscada/app/BusinessRuntimeProfile.h"
#include "powercommscada/app/DeploymentBusinessStore.h"

namespace powercommscada::app {
namespace {
bool known(QStringView business) {
    return business == u"forward" || business == u"auxiliary" || business == u"central";
}
}

QSet<QString> BusinessRuntimeProfile::webModules() const {
    QSet<QString> result{"identity"};
    if (!selected()) return result;
    result.unite({"acquisition", "points", "forwarding", "configuration", "communication",
                  "monitoring", "pointDiagnostics"});
    if (fullScada()) result.unite({"equipment", "alarms", "control", "history"});
    if (graphicalScreens()) result.insert("screens");
    return result;
}

bool BusinessRuntimeProfile::includesModule(QStringView id) const {
    if (id == u"persistence" || id == u"identity") return true;
    if (!selected()) return false;
    if (id == u"screens") return graphicalScreens();
    static const QSet<QString> shared{"project", "integration.powercore", "integration.forward",
        "realtime", "event", "history", "diagnostics"};
    static const QSet<QString> scada{"equipment", "alarm", "report", "control", "rules"};
    return shared.contains(id.toString()) || (fullScada() && scada.contains(id.toString()));
}

std::optional<BusinessRuntimeProfile> loadBusinessRuntimeProfile(const AppConfig &config, QString *error) {
    QString business = config.businessPresentation;
    if (business.isEmpty() && !config.businessSelection.directory.isEmpty()) {
        const auto state = DeploymentBusinessStore(config.businessSelection.directory,
                                                  config.businessSelection.instanceId).read();
        if (state.status != DeploymentBusinessStore::Status::Ok) {
            if (error) *error = QStringLiteral("业务运行配置无法核验，拒绝启动业务服务");
            return std::nullopt;
        }
        if (state.version) business = state.business;
    }
    if (!business.isEmpty() && !known(business)) {
        if (error) *error = QStringLiteral("业务运行配置无效");
        return std::nullopt;
    }
    return BusinessRuntimeProfile{business};
}

} // namespace powercommscada::app
