#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/app/ScopeReadAccess.h"
#include "powercommscada/app/CalculationRuntime.h"
#include "powercommscada/project/ICalculationRepository.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/IProjectRevisionRepository.h"
#include <QMutex>
#include <QThreadPool>
#include <functional>
#include <memory>

namespace powercommscada::app {

class ICalculationHttpBackend
{
public:
    virtual ~ICalculationHttpBackend() = default;
    virtual persistence::DbResult<std::optional<project::Project>> project(QStringView) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView) = 0;
    virtual persistence::DbResult<std::optional<project::CalculationConfigurationRecord>> find(QStringView, QStringView) = 0;
    virtual persistence::DbResult<project::CalculationSaveResult> save(
        const project::CalculationConfigurationRecord &, quint64, quint64, QStringView,
        QStringView, std::function<bool()>) = 0;
    virtual persistence::DbResult<std::optional<project::CalculationOperationRecord>> operation(QStringView, QStringView) = 0;
    virtual persistence::DbResult<project::DraftRuntimeModelSource> sources(QStringView) = 0;
};
using CalculationHttpBackendFactory = std::function<std::unique_ptr<ICalculationHttpBackend>()>;
CalculationHttpBackendFactory createMySqlCalculationHttpBackendFactory(
    AppConfig::IdentitySettings, std::shared_ptr<const ISecretProvider>);

/// First slice requires one project-scoped binding. Device references never grant
/// point or ancestor permissions. Each task owns its repositories and connections.
class CalculationHttpApi final : public QObject
{
public:
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumBodyBytes = project::MaximumCalculationConfigurationBytes + 4096;
    CalculationHttpApi(identity::BoundedAuthenticationWorker &, AuthenticationHttpPolicy,
                     CalculationHttpBackendFactory);
    ~CalculationHttpApi();
    QFuture<transport::HttpResponse> draft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> saveDraft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> sources(const transport::HttpRequest &);
    using RuntimeReader=std::function<std::optional<CalculatedPointView>(QStringView,QStringView)>;
    void setRuntimeReader(RuntimeReader reader,ScopeReadAccess access) {m_runtime=std::move(reader);m_scopeAccess=std::move(access);}
    using PreviewReader=std::function<QVector<CalculatedPointView>(const rules::CalculationConfiguration &)>;
    void setPreviewReader(PreviewReader reader){m_preview=std::move(reader);}
    QFuture<transport::HttpResponse> preview(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> latest(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> availability(const transport::HttpRequest &);
    // Shared point-set read. A revision is required for availability-only responses.
    QFuture<transport::HttpResponse> latestSet(const transport::HttpRequest &, const QString &, const QStringList &,
                                               const QString &expectedRevision = {});
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    enum class Mode { Draft, Published, Save, Operation, Sources };
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Mode);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    CalculationHttpBackendFactory m_backend;
    QThreadPool m_pool;
    mutable QMutex m_mutex;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
    RuntimeReader m_runtime;
    PreviewReader m_preview;
    ScopeReadAccess m_scopeAccess;
};
} // namespace powercommscada::app
