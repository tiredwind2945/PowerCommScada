#pragma once

#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/identity/AuthenticationWorker.h"

#include <functional>

namespace powercommscada::project {
class BoundedPublicationPreparationWorker;
class BoundedDraftArtifactWorker;
}

namespace powercommscada::app {

/// Project directory, drafts and publication HTTP boundary. Authentication and
/// CSRF rules are shared with the identity endpoints; workers own authorization.
class ProjectHttpApi final
{
public:
    using PublicationDispatchStarter = std::function<
        QFuture<PublicationDispatchStartResult>(project::PublicationTask, QString)>;
    using PublicationNodeOnline = std::function<QFuture<bool>(QString, QString)>;
    ProjectHttpApi(identity::BoundedAuthenticationWorker &worker,
                   AuthenticationHttpPolicy policy,
                   project::BoundedPublicationPreparationWorker *publications = nullptr,
                   PublicationDispatchStarter dispatch = {},
                   project::BoundedDraftArtifactWorker *draftArtifacts = nullptr,
                   PublicationDispatchStarter reconcile = {},
                   PublicationNodeOnline nodeOnline = {});

    QFuture<transport::HttpResponse> listProjects(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> projectRebuild(
        const transport::HttpRequest &request, const QString &directory, bool submit);
    QFuture<transport::HttpResponse> publicationTask(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> publicationSource(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftArtifactVersions(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> saveDraftArtifact(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createDraftRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftRevisionList(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createDraftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> updateDraftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> deleteDraftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftChannelList(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftChannelRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createDraftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> updateDraftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> pasteDraftPoints(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> deleteDraftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftPointList(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftPointRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createPublicationTask(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createActivationTask(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> cancelPublicationTask(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> dispatchPublicationTask(
        const transport::HttpRequest &request);

    QFuture<transport::HttpResponse> reconcilePublicationTask(
        const transport::HttpRequest &request);

private:
    QFuture<transport::HttpResponse> saveDraftChannel(
        const transport::HttpRequest &request, bool update);
    QFuture<transport::HttpResponse> saveDraftPoint(
        const transport::HttpRequest &request, bool update);
    QFuture<transport::HttpResponse> dispatchOrReconcile(
        const transport::HttpRequest &request, bool reconcile);
    QFuture<transport::HttpResponse> createPublicationTaskWithScope(
        const transport::HttpRequest &request, bool activationRequired);
    QFuture<transport::HttpResponse> draftRevisionWithAccess(
        const transport::HttpRequest &request, bool channelAccess,
        bool pointAccess = false);

    identity::BoundedAuthenticationWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    project::BoundedPublicationPreparationWorker *m_publications = nullptr;
    PublicationDispatchStarter m_dispatch;
    PublicationDispatchStarter m_reconcile;
    PublicationNodeOnline m_nodeOnline;
    project::BoundedDraftArtifactWorker *m_draftArtifacts = nullptr;
};

} // namespace powercommscada::app
