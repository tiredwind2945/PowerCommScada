#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/equipment/IEquipmentRepository.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include <QMutex>
#include <QThreadPool>
#include <functional>
#include <memory>

namespace powercommscada::app {

class IEquipmentHttpBackend
{
public:
    virtual ~IEquipmentHttpBackend() = default;
    virtual persistence::DbResult<std::optional<project::Project>> project(QStringView) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView) = 0;
    virtual persistence::DbResult<std::optional<equipment::EquipmentDirectoryRecord>> find(QStringView, QStringView) = 0;
    virtual persistence::DbResult<QString> projectScheme(QStringView, QStringView) = 0;
    virtual persistence::DbResult<equipment::EquipmentSaveResult> save(
        const equipment::EquipmentDirectoryRecord &, quint64, quint64, QStringView,
        QStringView, std::function<bool()>) = 0;
    virtual persistence::DbResult<std::optional<equipment::EquipmentOperationRecord>> operation(QStringView, QStringView) = 0;
};
using EquipmentHttpBackendFactory = std::function<std::unique_ptr<IEquipmentHttpBackend>()>;
EquipmentHttpBackendFactory createMySqlEquipmentHttpBackendFactory(
    AppConfig::IdentitySettings, std::shared_ptr<const ISecretProvider>);

/// First slice requires one project-scoped binding. Device references never grant
/// point or ancestor permissions. Each task owns its repositories and connections.
class EquipmentHttpApi final
{
public:
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumBodyBytes = equipment::MaximumEquipmentDirectoryBytes + 4096;
    EquipmentHttpApi(identity::BoundedAuthenticationWorker &, AuthenticationHttpPolicy,
                     EquipmentHttpBackendFactory);
    ~EquipmentHttpApi();
    QFuture<transport::HttpResponse> draft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> saveDraft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    enum class Mode { Draft, Published, Save, Operation };
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Mode);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    EquipmentHttpBackendFactory m_backend;
    QThreadPool m_pool;
    mutable QMutex m_mutex;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};
} // namespace powercommscada::app
