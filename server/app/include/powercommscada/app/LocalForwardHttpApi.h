#pragma once

#include "powercommscada/app/LocalForwardWorker.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <QObject>
#include <QSemaphore>
#include <memory>

namespace powercommscada::app {

// The local profile has one fixed administrator and one configuration scope.
// All database, parsing and runtime socket work remains on LocalForwardWorker.
class LocalForwardHttpApi final : public QObject {
public:
    enum class Action { SaveDraft, ReadDraft, ListDrafts, DiscardDraft, PublishDraft, Rebuild, Read, Directory, Selection, Catalog, Status, Apply, Retry, Import, MmsModel, Backup, Preview, Restore, Points, Changes, Events, Channels, Diagnostics, ReadMcpGrant, SetMcpGrant };
    LocalForwardHttpApi(identity::BoundedAuthenticationWorker &, LocalForwardWorker &,
                        AuthenticationHttpPolicy, QObject *parent = nullptr, QString instanceId = {});
    static std::size_t bodyLimit(QStringView method, QStringView path);
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Action);
private:
    identity::BoundedAuthenticationWorker &m_auth;
    LocalForwardWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    QString m_instanceId;
    std::shared_ptr<QSemaphore> m_largeRequestSlot=std::make_shared<QSemaphore>(1);
};
}
