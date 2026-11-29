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

QStringList BusinessRuntimeProfile::runtimeModules() const {
    QStringList modules{QStringLiteral("persistence"), QStringLiteral("identity")};
    if (!selected()) return modules;

    modules.append(QStringLiteral("project"));
    if (fullScada()) modules.append(QStringLiteral("equipment"));
    modules += {QStringLiteral("integration.powercore"), QStringLiteral("integration.forward"),
                QStringLiteral("realtime")};
    if (fullScada()) modules.append(QStringLiteral("alarm"));
    modules += {QStringLiteral("event"), QStringLiteral("history")};
    if (fullScada())
        modules += {QStringLiteral("report"), QStringLiteral("control"), QStringLiteral("rules")};
    if (graphicalScreens()) modules.append(QStringLiteral("screens"));
    modules.append(QStringLiteral("diagnostics"));
    return modules;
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
