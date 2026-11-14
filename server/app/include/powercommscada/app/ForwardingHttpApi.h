#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/project/IForwardingRepository.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/IProjectRevisionRepository.h"
#include <QMutex>
#include <QThreadPool>
#include <functional>
#include <memory>

namespace powercommscada::app {

class IForwardingHttpBackend
{
public:
    virtual ~IForwardingHttpBackend() = default;
    virtual persistence::DbResult<std::optional<project::Project>> project(QStringView) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView) = 0;
    virtual persistence::DbResult<std::optional<project::ForwardingConfigurationRecord>> find(QStringView, QStringView) = 0;
    virtual persistence::DbResult<project::ForwardingSaveResult> save(
        const project::ForwardingConfigurationRecord &, quint64, quint64, QStringView,
        QStringView, std::function<bool()>) = 0;
    virtual persistence::DbResult<std::optional<project::ForwardingOperationRecord>> operation(QStringView, QStringView) = 0;
    virtual persistence::DbResult<project::DraftRuntimeModelSource> sources(QStringView, const project::DraftSourcePageRequest &) = 0;
    virtual persistence::DbResult<QList<project::Channel>> channels(QStringView) = 0;
};
using ForwardingHttpBackendFactory = std::function<std::unique_ptr<IForwardingHttpBackend>()>;
ForwardingHttpBackendFactory createMySqlForwardingHttpBackendFactory(
    AppConfig::IdentitySettings, std::shared_ptr<const ISecretProvider>);

/// First slice requires one project-scoped binding. Device references never grant
/// point or ancestor permissions. Each task owns its repositories and connections.
class ForwardingHttpApi final
{
public:
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumBodyBytes = project::MaximumForwardingConfigurationBytes + 4096;
    ForwardingHttpApi(identity::BoundedAuthenticationWorker &, AuthenticationHttpPolicy,
                     ForwardingHttpBackendFactory, std::function<QJsonObject(QStringView,QStringView,QStringView)> runtime = {});
    ~ForwardingHttpApi();
    QFuture<transport::HttpResponse> draft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> runtime(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> saveDraft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> sources(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> sourcePage(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> inspectRcd(const transport::HttpRequest &);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    enum class Mode { Draft, Published, Runtime, Save, Operation, Sources, SourcePage, InspectRcd };
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Mode);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    ForwardingHttpBackendFactory m_backend;
    std::function<QJsonObject(QStringView,QStringView,QStringView)> m_runtime;
    QThreadPool m_pool;
    mutable QMutex m_mutex;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};
} // namespace powercommscada::app
