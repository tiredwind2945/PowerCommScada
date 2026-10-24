#pragma once
#include "powercommscada/app/PublicationBatchService.h"
#include "powercommscada/app/SessionHttpSecurity.h"
namespace powercommscada::app {
class PublicationBatchHttpApi final:public QObject {
public:
    PublicationBatchHttpApi(PublicationBatchService &,identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,QObject *parent=nullptr);
    QFuture<transport::HttpResponse> sources(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> create(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> find(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> dispatch(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> retryKnownOld(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> reconcile(const transport::HttpRequest &);
private:
    enum class Mode {Sources,Create,Find,Operation,Dispatch,Reconcile,Retry};
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &,Mode);
    PublicationBatchService &m_service;
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
};
}
