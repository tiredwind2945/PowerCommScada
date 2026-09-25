#pragma once

#include "powercommscada/app/TrustedRequestSource.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QSet>
#include <functional>

namespace powercommscada::project {
class BoundedPublicationPreparationWorker;
class BoundedDraftArtifactWorker;
}

namespace powercommscada::app {

struct AuthenticationHttpPolicy
{
    QSet<QString> allowedOrigins;
    qsizetype maximumLoginBodyBytes = 16 * 1024;
};

/// 人机认证 HTTP 边界。只负责严格请求解析、同源/CSRF、Cookie 和公开错误映射；
/// 用户、授权、会话状态仍由身份工作线程中的应用服务判定。
class AuthenticationHttpApi final
{
public:
    using PublicationDispatchStarter = std::function<
        QFuture<PublicationDispatchStartResult>(project::PublicationTask, QString)>;
    AuthenticationHttpApi(identity::BoundedAuthenticationWorker &worker,
                          AuthenticationHttpPolicy policy,
                          TrustedRequestSource source = TrustedRequestSource{},
                          project::BoundedPublicationPreparationWorker *publications = nullptr,
                          PublicationDispatchStarter dispatch = {},
                          project::BoundedDraftArtifactWorker *draftArtifacts = nullptr);

    QFuture<transport::HttpResponse> login(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> currentSession(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> logout(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> changePassword(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> lookupUser(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> listUsers(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> listProjects(
        const transport::HttpRequest &request);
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
    QFuture<transport::HttpResponse> createDraftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftChannel(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftChannelRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createDraftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftPoint(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> draftPointRevision(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createPublicationTask(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> createActivationTask(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> dispatchPublicationTask(
        const transport::HttpRequest &request);

    static QByteArray sessionCookieName();

private:
    bool originAllowed(const transport::HttpRequest &request) const;
    QFuture<transport::HttpResponse> createPublicationTaskWithScope(
        const transport::HttpRequest &request, bool activationRequired);
    QFuture<transport::HttpResponse> draftRevisionWithAccess(
        const transport::HttpRequest &request, bool channelAccess,
        bool pointAccess = false);

    identity::BoundedAuthenticationWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    TrustedRequestSource m_source;
    project::BoundedPublicationPreparationWorker *m_publications = nullptr;
    PublicationDispatchStarter m_dispatch;
    project::BoundedDraftArtifactWorker *m_draftArtifacts = nullptr;
};

}  // namespace powercommscada::app
