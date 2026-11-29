#pragma once

#include "powercommscada/app/AppConfig.h"
#include <QSet>
#include <QString>
#include <QStringList>
#include <optional>

namespace powercommscada::app {

// Runtime composition is based only on operator configuration or the private,
// authenticated deployment selection. This policy never grants permissions.
struct BusinessRuntimeProfile {
    QString business;
    bool selected() const { return !business.isEmpty(); }
    bool fullScada() const { return business == u"auxiliary" || business == u"central"; }
    bool graphicalScreens() const { return business == u"central"; }
    QSet<QString> webModules() const;
    QStringList runtimeModules() const;
};

std::optional<BusinessRuntimeProfile> loadBusinessRuntimeProfile(const AppConfig &, QString *error);

} // namespace powercommscada::app
