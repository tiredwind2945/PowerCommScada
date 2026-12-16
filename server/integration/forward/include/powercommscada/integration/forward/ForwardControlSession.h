#pragma once

#include "powercommscada/integration/forward/ForwardControlAdmission.h"
#include <QHash>

namespace powercommscada::integration::forward_ {

// Transport-independent host coordinator. Construct and invoke on the control
// worker. The transport supplies an authenticated session handle and a resolved
// stable point, never the remote address as an authorization credential.
class ForwardControlSession final {
public:
    enum class Decision { Accepted, Rejected, Pending, NoReply };
    ForwardControlSession(ForwardControlAdmission &,control::ControlService &,control::IControlRepository &);

    Decision select(QStringView session,QStringView point,control::ControlAction,
                    const QDateTime &deadlineUtc,const QDateTime &nowUtc,control::ControlParameter parameter={},
                    QStringView authenticatedOperationId={});
    Decision execute(QStringView session,QStringView point,control::ControlAction,const QDateTime &nowUtc,
                     control::ControlParameter parameter={});
    // Native relay only: admit and execute in a single exchange. The gate must
    // bind the one-shot transport claim and is checked again before dispatch.
    Decision executeDirect(QStringView session,QStringView point,control::ControlAction,
                           const QDateTime &deadlineUtc,const QDateTime &nowUtc,
                           control::ControlParameter parameter,const std::function<bool()> &permit);
    Decision cancel(QStringView session,QStringView point,control::ControlAction,const QDateTime &nowUtc,
                    control::ControlParameter parameter={});
    // Called only by the authenticated downstream result path. Bind the exact
    // durable command and current node generation; never pass an upstream value.
    Decision receipt(QStringView session,QStringView project,QStringView commandId,quint64 executionGeneration,
                     control::ControlStatus,const QDateTime &nowUtc);
    // Also used for expiry and invalidated tokens. Never re-dispatches.
    void abandon(QStringView session,const QDateTime &nowUtc);
private:
    struct Operation {
        ForwardControlPeer peer;
        QString point, project, id;
        control::ControlAction action;
        control::ControlParameter parameter;
        bool executing = false;
    };
    bool matches(QStringView,QStringView,control::ControlAction,const control::ControlParameter &,const Operation &) const;
    static bool samePeer(const ForwardControlPeer &,const ForwardControlPeer &);
    ForwardControlAdmission &m_admission;
    control::ControlService &m_service;
    control::IControlRepository &m_repository;
    QHash<QString,Operation> m_operations;
};
}
