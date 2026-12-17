#include "powercommscada/app/IdentityAdministrationHttpApi.h"
#include "powercommscada/identity/audit/AuditWriter.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>

Q_LOGGING_CATEGORY(lcIdentityAdministration, "scada.security.identity-administration")

namespace powercommscada::app {
using namespace session_http;
namespace {
using identity::AdministrationOperation;
using identity::AdministrationRequest;
bool keys(const QJsonObject &object, const QSet<QString> &allowed) {
    for (auto i = object.begin(); i != object.end(); ++i)
        if (!allowed.contains(i.key())) return false;
    return true;
}
bool textField(const QJsonObject &o, const char *key, QString *out, bool required = true) {
    const auto value = o.value(QLatin1String(key));
    if (value.isUndefined() && !required) return true;
    if (!value.isString() || value.toString().size() > 1024) return false;
    *out = value.toString();
    return !required || !out->isEmpty();
}
bool booleanField(const QJsonObject &o, bool *out, bool required = true) {
    const auto value = o.value(QStringLiteral("enabled"));
    if (value.isUndefined() && !required) return true;
    if (!value.isBool()) return false;
    *out = value.toBool();
    return true;
}
bool version(const QJsonValue &value, quint64 *out) {
    if (!value.isString() || !QRegularExpression(QStringLiteral("^[1-9][0-9]{0,19}$")).match(value.toString()).hasMatch()) return false;
    bool ok = false; *out = value.toString().toULongLong(&ok); return ok && *out > 0;
}
bool utc(QString text, QDateTime *out) {
    if (text.isEmpty()) { *out = {}; return true; }
    if (!text.endsWith(QLatin1Char('Z'))) return false;
    *out = QDateTime::fromString(text, Qt::ISODateWithMs);
    return out->isValid() && out->timeSpec() == Qt::UTC;
}
bool parseRead(const transport::HttpRequest &http, AdministrationRequest *out) {
    if (http.query.size() > 4096) return false;
    const QUrlQuery query(http.query);
    QHash<QString, QString> values;
    const QSet<QString> allowed{QStringLiteral("schemaVersion"),QStringLiteral("projectId"),QStringLiteral("section"),QStringLiteral("limit"),QStringLiteral("after"),QStringLiteral("fromUtc"),QStringLiteral("untilUtc"),QStringLiteral("actorId"),QStringLiteral("action"),QStringLiteral("outcome"),QStringLiteral("subjectId"),QStringLiteral("export"),QStringLiteral("throughAuditId"),QStringLiteral("order"),QStringLiteral("userId"),QStringLiteral("search"),QStringLiteral("userStatus"),QStringLiteral("username"),QStringLiteral("moduleId"),QStringLiteral("requestId"),QStringLiteral("taskId"),QStringLiteral("commandId"),QStringLiteral("reasonCode"),QStringLiteral("sourceId"),QStringLiteral("configRevision"),QStringLiteral("relatedUserId"),QStringLiteral("auditScope"),QStringLiteral("category"),QStringLiteral("level")};
    for (const auto &pair : query.queryItems(QUrl::FullyDecoded)) {
        if (!allowed.contains(pair.first) || values.contains(pair.first) || pair.second.size() > 1024) return false;
        values.insert(pair.first,pair.second);
    }
    if (values.value(QStringLiteral("schemaVersion")) != QStringLiteral("1")) return false;
    out->projectId = values.value(QStringLiteral("projectId"));
    const auto section = values.value(QStringLiteral("section"));
    const QHash<QString, AdministrationOperation> sections{{QStringLiteral("users"),AdministrationOperation::ListUsers},{QStringLiteral("roles"),AdministrationOperation::ListRoles},{QStringLiteral("bindings"),AdministrationOperation::ListBindings},{QStringLiteral("systems"),AdministrationOperation::ListSystems},{QStringLiteral("audit"),AdministrationOperation::ListAudit},{QStringLiteral("permissions"),AdministrationOperation::ListPermissions},{QStringLiteral("sessions"),AdministrationOperation::ListSessions},{QStringLiteral("access"),AdministrationOperation::GetEffectiveAccess},{QStringLiteral("memberCandidate"),AdministrationOperation::ListMemberCandidate},{QStringLiteral("capabilities"),AdministrationOperation::ListCapabilities}};
    if (!sections.contains(section) || out->projectId.isEmpty()) return false;
    out->operation = sections.value(section);
    out->targetUserId=values.value(QStringLiteral("userId"));
    out->lookupUsername=values.value(QStringLiteral("username"));
    out->search=values.value(QStringLiteral("search"));
    out->userStatus=values.value(QStringLiteral("userStatus"),QStringLiteral("all"));
    if ((section==u"sessions"||section==u"access")&&out->targetUserId.isEmpty())return false;
    if(values.contains(QStringLiteral("userId"))&&section!=u"sessions"&&section!=u"access"&&section!=u"bindings")return false;
    if ((values.contains(QStringLiteral("search"))||values.contains(QStringLiteral("userStatus")))&&section!=u"users")return false;
    if (values.contains(QStringLiteral("username"))&&section!=u"memberCandidate")return false;
    if(section==u"memberCandidate"&&(out->lookupUsername.isEmpty()||out->lookupUsername.size()>128
        ||values.contains(QStringLiteral("limit"))||values.contains(QStringLiteral("after"))))return false;
    if (values.contains(QStringLiteral("limit"))) {
        bool ok=false; out->limit=values.value(QStringLiteral("limit")).toInt(&ok);
        if (!ok || out->limit<1 || out->limit>100) return false;
    }
    out->after=values.value(QStringLiteral("after"),QStringLiteral(""));
    out->throughAuditId=values.value(QStringLiteral("throughAuditId"));
    if (values.contains(QStringLiteral("order"))) {
        const auto order = values.value(QStringLiteral("order"));
        if (section != u"audit" || (order != u"asc" && order != u"desc")) return false;
        out->auditDescending = order == u"desc";
    }
    out->actorId=values.value(QStringLiteral("actorId"));
    out->action=values.value(QStringLiteral("action"));
    out->outcome=values.value(QStringLiteral("outcome"));
    out->subjectId=values.value(QStringLiteral("subjectId"));
    out->auditModuleId=values.value(QStringLiteral("moduleId"));
    out->auditRequestId=values.value(QStringLiteral("requestId"));
    out->auditTaskId=values.value(QStringLiteral("taskId"));
    out->auditCommandId=values.value(QStringLiteral("commandId"));
    out->auditReasonCode=values.value(QStringLiteral("reasonCode"));
    out->auditSourceId=values.value(QStringLiteral("sourceId"));
    out->auditConfigRevision=values.value(QStringLiteral("configRevision"));
    out->relatedUserId=values.value(QStringLiteral("relatedUserId"));
    out->auditCategory=values.value(QStringLiteral("category"));out->auditLevel=values.value(QStringLiteral("level"));
    if((values.contains("category")&&!identity::audit::validAuditCategory(out->auditCategory))
        ||(values.contains("level")&&!identity::audit::validOnlineAuditLevelFilter(out->auditLevel)))return false;
    out->auditScope=values.value(QStringLiteral("auditScope"),QStringLiteral("project"));
    if(out->auditScope!=u"project"&&out->auditScope!=u"instance")return false;
    if (!utc(values.value(QStringLiteral("fromUtc")),&out->fromUtc)
        || !utc(values.value(QStringLiteral("untilUtc")),&out->untilUtc)) return false;
    if (values.contains(QStringLiteral("export"))) {
        if (values.value(QStringLiteral("export")) != QStringLiteral("true") || section != QStringLiteral("audit")) return false;
        out->exportAudit=true;
    }
    if (section != QStringLiteral("audit")) {
        for (const auto &key : {"fromUtc","untilUtc","actorId","action","outcome","subjectId","throughAuditId","moduleId","requestId","taskId","commandId","reasonCode","sourceId","configRevision","relatedUserId","auditScope","category","level"})
            if (values.contains(QLatin1String(key))) return false;
    }
    return true;
}
bool parseMutation(const transport::HttpRequest &http, AdministrationRequest *out) {
    if (!QUrlQuery(http.query).isEmpty() || !contentTypeIsJson(http) || http.body.isEmpty() || http.body.size()>32*1024) return false;
    QJsonParseError error;
    const auto document=QJsonDocument::fromJson(http.body,&error);
    if (error.error!=QJsonParseError::NoError || !document.isObject()) return false;
    auto o=document.object();
    if (!keys(o,{QStringLiteral("schemaVersion"),QStringLiteral("projectId"),QStringLiteral("operation"),QStringLiteral("expectedRowVersion"),QStringLiteral("user"),QStringLiteral("role"),QStringLiteral("binding"),QStringLiteral("system"),QStringLiteral("password"),QStringLiteral("targetUserId"),QStringLiteral("sessionId")})
        || o.value(QStringLiteral("schemaVersion")) != QJsonValue(1)
        || !textField(o,"projectId",&out->projectId)) return false;
    QString operation;
    if (!textField(o,"operation",&operation)) return false;
    const QHash<QString,AdministrationOperation> operations{{QStringLiteral("createUser"),AdministrationOperation::CreateUser},{QStringLiteral("updateUser"),AdministrationOperation::UpdateUser},{QStringLiteral("createRole"),AdministrationOperation::CreateRole},{QStringLiteral("updateRole"),AdministrationOperation::UpdateRole},{QStringLiteral("createBinding"),AdministrationOperation::CreateBinding},{QStringLiteral("updateBinding"),AdministrationOperation::UpdateBinding},{QStringLiteral("createSystem"),AdministrationOperation::CreateSystem},{QStringLiteral("updateSystem"),AdministrationOperation::UpdateSystem},{QStringLiteral("resetPassword"),AdministrationOperation::ResetPassword},{QStringLiteral("revokeSession"),AdministrationOperation::RevokeSession},{QStringLiteral("addProjectMember"),AdministrationOperation::AddProjectMember},{QStringLiteral("removeProjectMember"),AdministrationOperation::RemoveProjectMember}};
    if (!operations.contains(operation)) return false;
    out->operation=operations.value(operation);
    const bool create=operation.startsWith(QStringLiteral("create"));
    if (!create && !version(o.value(QStringLiteral("expectedRowVersion")),&out->expectedRowVersion)) return false;
    if (create && o.contains(QStringLiteral("expectedRowVersion"))) return false;
    const bool accountAction=out->operation==AdministrationOperation::ResetPassword
        ||out->operation==AdministrationOperation::RevokeSession||out->operation==AdministrationOperation::AddProjectMember
        ||out->operation==AdministrationOperation::RemoveProjectMember;
    if(accountAction) {
        for(const auto &key:{"user","role","binding","system"})if(o.contains(QLatin1String(key)))return false;
        if(!textField(o,"targetUserId",&out->targetUserId))return false;
        if(out->operation==AdministrationOperation::ResetPassword) {
            if(!textField(o,"password",&out->password)||o.contains(QStringLiteral("sessionId")))return false;
        } else if(o.contains(QStringLiteral("password")))return false;
        if(out->operation==AdministrationOperation::RevokeSession) {
            if(!textField(o,"sessionId",&out->sessionId))return false;
        } else if(o.contains(QStringLiteral("sessionId")))return false;
        return true;
    }
    if(o.contains(QStringLiteral("targetUserId"))||o.contains(QStringLiteral("sessionId")))return false;
    QString entity;
    if (operation.endsWith(QStringLiteral("User"))) entity=QStringLiteral("user");
    if (operation.endsWith(QStringLiteral("Role"))) entity=QStringLiteral("role");
    if (operation.endsWith(QStringLiteral("Binding"))) entity=QStringLiteral("binding");
    if (operation.endsWith(QStringLiteral("System"))) entity=QStringLiteral("system");
    for (const auto &key : {"user","role","binding","system"})
        if (QLatin1String(key)!=entity && o.contains(QLatin1String(key))) return false;
    if (!o.value(entity).isObject()) return false;
    const auto value=o.value(entity).toObject();
    auto id=[&](const char *name,QString *target) {
        if (!textField(value,name,target,!create)) return false;
        if (target->isEmpty()) *target=QUuid::createUuid().toString(QUuid::WithoutBraces);
        return true;
    };
    if (entity==QStringLiteral("user")) {
        if (!keys(value,{QStringLiteral("userId"),QStringLiteral("username"),QStringLiteral("displayName"),QStringLiteral("enabled")})
            || !id("userId",&out->user.userId) || !textField(value,"username",&out->user.username,create)
            || !textField(value,"displayName",&out->user.displayName) || !booleanField(value,&out->user.enabled)) return false;
        if (create && !textField(o,"password",&out->password)) return false;
    } else if (entity==QStringLiteral("role")) {
        if (!keys(value,{QStringLiteral("roleId"),QStringLiteral("name"),QStringLiteral("permissions"),QStringLiteral("delegablePermissions"),QStringLiteral("enabled")})
            || !id("roleId",&out->role.roleId) || !textField(value,"name",&out->role.name) || !booleanField(value,&out->role.enabled)
            || !value.value(QStringLiteral("permissions")).isArray()) return false;
        const auto permissions=value.value(QStringLiteral("permissions")).toArray();
        if (permissions.size()>100) return false;
        for (const auto &permission : permissions) {
            if (!permission.isString() || out->role.permissions.contains(permission.toString())) return false;
            out->role.permissions.insert(permission.toString());
        }
        const auto delegable=value.value(QStringLiteral("delegablePermissions"));
        if(!delegable.isUndefined()) {
            if(!delegable.isArray()||delegable.toArray().size()>100)return false;
            for(const auto &permission:delegable.toArray()) {
                if(!permission.isString()||out->role.delegablePermissions.contains(permission.toString()))return false;
                out->role.delegablePermissions.insert(permission.toString());
            }
        }
    } else if (entity==QStringLiteral("binding")) {
        QString subject,scope,from,until;
        if (!keys(value,{QStringLiteral("bindingId"),QStringLiteral("subjectType"),QStringLiteral("subjectId"),QStringLiteral("roleId"),QStringLiteral("scopeType"),QStringLiteral("scopeId"),QStringLiteral("scopeMatchPolicy"),QStringLiteral("validFrom"),QStringLiteral("validUntil"),QStringLiteral("enabled")})
            || !id("bindingId",&out->binding.bindingId) || !textField(value,"subjectType",&subject)
            || !identity::parseSubjectType(subject,&out->binding.subjectType)
            || !textField(value,"subjectId",&out->binding.subjectId) || !textField(value,"roleId",&out->binding.roleId)
            || !textField(value,"scopeType",&scope) || !identity::parseScopeType(scope,&out->binding.scopeType)
            || !textField(value,"scopeId",&out->binding.scopeId)
            || !textField(value,"validFrom",&from,false) || !textField(value,"validUntil",&until,false)
            || !utc(from,&out->binding.validFromUtc) || !utc(until,&out->binding.validUntilUtc)
            || !booleanField(value,&out->binding.enabled)) return false;
        const auto policy = value.value(QStringLiteral("scopeMatchPolicy"));
        if (!policy.isUndefined() && (!policy.isString() || !identity::parseScopeMatchPolicy(policy.toString(), &out->binding.scopeMatchPolicy))) return false;
        out->binding.projectId=out->projectId;
    } else {
        if (!keys(value,{QStringLiteral("systemId"),QStringLiteral("displayName"),QStringLiteral("nodeId"),QStringLiteral("channelId"),QStringLiteral("peerIdentity"),QStringLiteral("trustMode"),QStringLiteral("enabled")})
            || !id("systemId",&out->system.systemId) || !textField(value,"displayName",&out->system.displayName)
            || !textField(value,"nodeId",&out->system.nodeId,false) || !textField(value,"channelId",&out->system.channelId,false)
            || !textField(value,"peerIdentity",&out->system.peerIdentity,false)
            || !textField(value,"trustMode",&out->system.trustMode) || !booleanField(value,&out->system.enabled,!create)) return false;
        out->system.projectId=out->projectId;
    }
    return !o.contains(QStringLiteral("password")) || out->operation==AdministrationOperation::CreateUser;
}
QString timestamp(const QDateTime &value) { return value.isValid()?value.toUTC().toString(Qt::ISODateWithMs):QString(); }
QJsonObject serialize(const identity::AdministrationResult &result,const QString &projectId,const QString &targetUserId) {
    const auto strings=[](const auto &collection){auto sorted=collection.values();std::sort(sorted.begin(),sorted.end());QJsonArray out;for(const auto &key:sorted)out.append(key);return out;};
    QJsonArray users,roles,bindings,systems,audit,permissions,sessions,effectiveAccess,actions;
    for (const auto &u : result.users) users.append(QJsonObject{{"userId",u.userId},{"username",u.username},{"displayName",u.displayName},{"enabled",u.enabled},{"passwordChangeRequired",false},{"authzVersion",QString::number(u.authzVersion)},{"rowVersion",QString::number(u.rowVersion)},{"createdAt",timestamp(u.createdAtUtc)},{"updatedAt",timestamp(u.updatedAtUtc)}});
    for (const auto &r : result.roles) {
        auto sorted=r.permissions.values(); std::sort(sorted.begin(),sorted.end());
        QJsonArray p; for (const auto &key : sorted) p.append(key);
        roles.append(QJsonObject{{"roleId",r.roleId},{"name",r.name},{"permissions",p},{"delegablePermissions",strings(r.delegablePermissions)},{"enabled",r.enabled},{"rowVersion",QString::number(r.rowVersion)},{"createdAt",timestamp(r.createdAtUtc)},{"updatedAt",timestamp(r.updatedAtUtc)}});
    }
    for (const auto &b : result.bindings) bindings.append(QJsonObject{{"bindingId",b.bindingId},{"subjectType",identity::subjectTypeName(b.subjectType)},{"subjectId",b.subjectId},{"roleId",b.roleId},{"projectId",b.projectId},{"scopeType",identity::scopeTypeName(b.scopeType)},{"scopeId",b.scopeId},{"scopeMatchPolicy",identity::scopeMatchPolicyName(b.scopeMatchPolicy)},{"validFrom",timestamp(b.validFromUtc)},{"validUntil",timestamp(b.validUntilUtc)},{"enabled",b.enabled},{"rowVersion",QString::number(b.rowVersion)},{"createdAt",timestamp(b.createdAtUtc)},{"updatedAt",timestamp(b.updatedAtUtc)}});
    for (const auto &s : result.systems) systems.append(QJsonObject{{"systemId",s.systemId},{"projectId",s.projectId},{"displayName",s.displayName},{"nodeId",s.nodeId},{"channelId",s.channelId},{"peerIdentity",s.peerIdentity},{"trustMode",s.trustMode},{"enabled",s.enabled},{"authzVersion",QString::number(s.authzVersion)},{"rowVersion",QString::number(s.rowVersion)},{"createdAt",timestamp(s.createdAtUtc)},{"updatedAt",timestamp(s.updatedAtUtc)}});
    for (const auto &a : result.audit) audit.append(QJsonObject{{"auditId",a.auditId},{"projectId",a.projectId},{"actorId",a.actorId},{"action",a.action},{"subjectType",a.subjectType},{"subjectId",a.subjectId},{"outcome",a.outcome},{"occurredAt",timestamp(a.occurredAtUtc)},{"details",a.details},{"moduleId",a.moduleId},{"stableId",a.stableId},{"context",identity::audit::encodeAuditContext(a.auditContext)},{"payloadSha256",QString::fromLatin1(a.payloadSha256)},{"categories",QJsonArray::fromStringList(identity::audit::auditCategories(a.action))},{"level",identity::audit::auditLevel(a.action,a.outcome)}});
    for (const auto &p : result.permissions) permissions.append(p);
    for(const auto &a:result.availableActions)actions.append(a);
    for(const auto &s:result.sessions)sessions.append(QJsonObject{{"sessionId",s.sessionId},{"userId",s.userId},{"issuedAt",timestamp(s.issuedAtUtc)},{"lastActivityAt",timestamp(s.lastActivityAtUtc)},{"idleExpiresAt",timestamp(s.idleExpiresAtUtc)},{"absoluteExpiresAt",timestamp(s.absoluteExpiresAtUtc)},{"revokedAt",timestamp(s.revokedAtUtc)},{"rowVersion",QString::number(s.rowVersion)},{"currentSession",s.currentSession}});
    for(const auto &a:result.effectiveAccess) {
        const auto &b=a.binding;
        effectiveAccess.append(QJsonObject{{"subjectId",b.subjectId},{"subjectType",identity::subjectTypeName(b.subjectType)},{"bindingId",b.bindingId},{"roleId",b.roleId},{"projectId",b.projectId},{"scopeType",identity::scopeTypeName(b.scopeType)},{"scopeId",b.scopeId},{"scopeMatchPolicy",identity::scopeMatchPolicyName(b.scopeMatchPolicy)},{"validFrom",timestamp(b.validFromUtc)},{"validUntil",timestamp(b.validUntilUtc)},{"permissions",strings(a.role.permissions)},{"delegablePermissions",strings(a.role.delegablePermissions)},{"roleEnabled",a.role.enabled},{"bindingEnabled",b.enabled},{"state",a.state}});
    }
    QJsonArray descriptors;
    for(const auto &key:result.permissions) {
        QString module=key.section('.',0,0);
        const bool sensitive=key.startsWith(u"control.")||key.startsWith(u"secret.")||key.startsWith(u"backup.")||key.endsWith(u"manage")||key.endsWith(u"publish")||key==u"iam.user.reset_password"||key==u"iam.session.revoke";
        descriptors.append(QJsonObject{{"key",key},{"module",module},{"sensitive",sensitive}});
    }
    QJsonArray templates;
    const auto roleTemplate=[&](const char *id,const char *name,const QStringList &keys,const QStringList &delegable=QStringList{}) {
        QJsonArray allowed,ceiling;for(const auto &key:keys)if(result.permissions.contains(key))allowed.append(key);for(const auto &key:delegable)if(result.permissions.contains(key))ceiling.append(key);
        templates.append(QJsonObject{{"templateId",QString::fromLatin1(id)},{"name",QString::fromUtf8(name)},{"permissions",allowed},{"delegablePermissions",ceiling}});
    };
    if(!result.permissions.isEmpty()) {
        roleTemplate("operator-viewer","运行查看员",{"workspace.ops.enter","project.read","point.read","screen.view","alarm.read","event.read","history.read","identity.password.change_self"});
        roleTemplate("operator","运行操作员",{"workspace.ops.enter","project.read","point.read","screen.view","alarm.read","alarm.ack","event.read","history.read","identity.password.change_self"});
        roleTemplate("engineer","工程配置员",{"workspace.engineering.enter","project.read","project.edit","equipment.read","equipment.edit","channel.edit","point.edit","screen.edit","rule.edit","project.validate","identity.password.change_self"});
        roleTemplate("publisher","工程发布员",{"workspace.engineering.enter","project.read","project.validate","project.publish","project.rollback","identity.password.change_self"});
        roleTemplate("maintenance-viewer","维护查看员",{"workspace.diagnostics.enter","project.read","diagnostics.read","logs.read","identity.password.change_self"});
        roleTemplate("identity-admin","身份管理员",{"workspace.engineering.enter","project.read","iam.user.read","iam.user.manage","iam.user.reset_password","iam.member.manage","iam.role.read","iam.role.manage","iam.system.read","iam.system.manage","iam.session.read","iam.session.revoke","identity.password.change_self"},result.permissions);
        roleTemplate("auditor","审计员",{"workspace.diagnostics.enter","project.read","iam.user.read","iam.role.read","iam.system.read","audit.read","audit.export","identity.password.change_self"});
    }
    return {{"schemaVersion",1},{"projectId",projectId},{"users",users},{"roles",roles},{"bindings",bindings},{"systems",systems},{"audit",audit},{"permissions",permissions},{"nextAfter",result.nextAfter},{"throughAuditId",result.throughAuditId},{"targetUserId",targetUserId.isEmpty()&&result.users.size()==1?result.users.first().userId:targetUserId},{"sessions",sessions},{"effectiveAccess",effectiveAccess},{"availableActions",actions},{"permissionDescriptors",descriptors},{"roleTemplates",templates},{"minimumPasswordCharacters",result.minimumPasswordCharacters}};
}
}
IdentityAdministrationHttpApi::IdentityAdministrationHttpApi(identity::BoundedAuthenticationWorker &worker,AuthenticationHttpPolicy policy,bool archiveReadsEnabled):m_worker(worker),m_policy(std::move(policy)),m_archiveReadsEnabled(archiveReadsEnabled) {}
QFuture<transport::HttpResponse> IdentityAdministrationHttpApi::read(const transport::HttpRequest &r) { return dispatch(r,false); }
QFuture<transport::HttpResponse> IdentityAdministrationHttpApi::mutate(const transport::HttpRequest &r) { return dispatch(r,true); }
QFuture<transport::HttpResponse> IdentityAdministrationHttpApi::dispatch(const transport::HttpRequest &request,bool mutation) {
    const auto context=responseContext(request);
    if (mutation && !originAllowed(request,m_policy)) return ready(publicError(context,403,QStringLiteral("AUTH_ORIGIN_REJECTED"),QStringLiteral("请求来源不受信任")));
    auto session=cookie(request,kSessionCookieName);
    if (session.state!=CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value); auto response=publicError(context,401,QStringLiteral("AUTH_SESSION_INVALID"),QStringLiteral("登录会话无效或已过期")); addClearedCookies(&response); return ready(std::move(response));
    }
    if (mutation) {
        auto header=request.headers.value(QStringLiteral("x-csrf-token")).toLatin1();
        auto expected=csrfToken(session.value);
        const bool accepted=canonicalToken(header)&&constantTimeEqual(expected,header);
        wipe(header);wipe(expected);
        if (!accepted) { wipe(session.value);return ready(publicError(context,403,QStringLiteral("AUTH_CSRF_REJECTED"),QStringLiteral("请求校验失败"))); }
    }
    AdministrationRequest operation;
    const bool valid=mutation?parseMutation(request,&operation):parseRead(request,&operation);
    if (!valid) { wipe(session.value); wipe(operation.password);return ready(publicError(context,400,QStringLiteral("IAM_REQUEST_INVALID"),QStringLiteral("身份管理请求参数无效"))); }
    const QString projectId=operation.projectId;
    const QString targetUserId=operation.targetUserId;
    operation.auditContext.requestId=request.requestId.isEmpty()?QUuid::createUuid().toString(QUuid::WithoutBraces):request.requestId;
    operation.auditContext.sourceId=request.peerAddress.isEmpty()?QStringLiteral("transport"):QStringLiteral("peer:")+request.peerAddress;
    operation.rawToken=QString::fromLatin1(session.value);wipe(session.value);
    auto submitted=m_worker.submit(std::move(operation));
    if (!submitted.accepted()) return ready(unavailableResponse(context,submitted.status==identity::AuthenticationSubmitStatus::CapacityExceeded));
    return submitted.result.then(QtFuture::Launch::Sync,[context,projectId,targetUserId,archiveReadsEnabled=m_archiveReadsEnabled](identity::AdministrationResult result) {
        using O=identity::AdministrationOutcome;
        switch(result.outcome) {
        case O::Success: { auto body=serialize(result,projectId,targetUserId);body.insert("auditArchiveReadEnabled",archiveReadsEnabled);auto response=transport::HttpResponse::json(body,200);disableCaching(&response);return response; }
        case O::InvalidSession: { auto response=publicError(context,401,QStringLiteral("AUTH_SESSION_INVALID"),QStringLiteral("登录会话无效或已过期"));addClearedCookies(&response);return response; }
        case O::InvalidRequest:return publicError(context,400,QStringLiteral("IAM_REQUEST_INVALID"),QStringLiteral("身份管理请求参数无效"));
        case O::Forbidden:return publicError(context,403,QStringLiteral("IAM_ACCESS_DENIED"),QStringLiteral("无权执行该工程的身份管理操作"));
        case O::NotFound:return publicError(context,404,QStringLiteral("IAM_NOT_FOUND"),QStringLiteral("该工程中没有此对象"));
        case O::Conflict:return publicError(context,409,QStringLiteral("IAM_CONFLICT"),QStringLiteral("对象版本已变化或操作将锁死身份管理，请刷新后重试"));
        case O::ServiceUnavailable:
            qCWarning(lcIdentityAdministration).noquote()
                << QStringLiteral("requestId=%1 diagnostic=%2").arg(context.requestId,result.diagnosticCode);
            return unavailableResponse(context,false);
        }
        return unavailableResponse(context,false);
    });
}
}
