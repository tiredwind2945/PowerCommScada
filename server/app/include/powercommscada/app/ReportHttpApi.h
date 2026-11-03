#pragma once
#include "SessionHttpSecurity.h"
#include "ScopeReadAccess.h"
#include "AppConfig.h"
#include "SecretProvider.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/persistence/mysql/MySqlReportRepository.h"
#include <QThreadPool>
#include <QMutex>
#include <QSet>
#include <atomic>
namespace powercommscada::app {
class ReportHttpApi final {
public:
 ReportHttpApi(identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>);
 ~ReportHttpApi();
 void setScopeReadAccess(ScopeReadAccess access){m_scope=std::move(access);}
 QFuture<transport::HttpResponse> handle(const transport::HttpRequest &);
 void stop();void resume();
private:
 using Repo=persistence::mysql::MySqlReportRepository;
 persistence::DbResult<std::unique_ptr<Repo>> repository();
 identity::CurrentSessionResult current(const QString &token);
 bool allowed(const identity::CurrentSessionResult &,const QJsonObject &,bool exporting) const;
 void generate(QJsonObject,QString token);
 identity::BoundedAuthenticationWorker &m_auth;AuthenticationHttpPolicy m_policy;AppConfig::IdentitySettings m_settings;std::shared_ptr<const ISecretProvider> m_secrets;ScopeReadAccess m_scope;
 QSet<QString> m_scheduled;QThreadPool m_http,m_jobs;QMutex m_mutex,m_initialize;bool m_initialized=false;int m_inFlight=0;std::atomic_bool m_stopping{false};
};
}
