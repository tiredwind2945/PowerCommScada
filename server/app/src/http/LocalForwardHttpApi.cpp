#include "powercommscada/app/LocalForwardHttpApi.h"
#include <powercomm/forwardwire/LocalMemoryLog.h>
#include "application/LocalForwardConfigBackup.h"
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>
#include <QUrlQuery>
#include <algorithm>
#include <limits>

namespace powercommscada::app {
namespace {
namespace S = session_http;
using Action = LocalForwardHttpApi::Action;
using Reply = LocalForwardWorker::Reply;
using Status = LocalForwardWorker::Coordinator::Status;
using HttpResponse = transport::HttpResponse;
constexpr qsizetype MaximumBackupBytes=PowerCommForwarder::LocalForwardConfigBackup::MaximumArchiveBytes;
constexpr qsizetype MaximumConfigurationBytes=PowerCommForwarder::LocalForwardConfigStore::MaximumConfigurationBytes+64*1024;
constexpr qsizetype MaximumPointTableBytes=2*1024*1024;
constexpr qsizetype MaximumImportBytes=MaximumConfigurationBytes+((MaximumPointTableBytes+2)/3)*4+64*1024;

bool exactKeys(const QJsonObject &object, const QSet<QString> &required, const QSet<QString> &optional={}) {
    for (const auto &key : required) if (!object.contains(key)) return false;
    for (auto i=object.begin();i!=object.end();++i) if (!required.contains(i.key()) && !optional.contains(i.key())) return false;
    return true;
}
bool generation(const QJsonValue &value,qint64 *out) {
    if (!value.isString()) return false;
    const auto text=value.toString(); bool ok=false; const auto number=text.toLongLong(&ok);
    if (!ok || number<0 || text!=QString::number(number)) return false;
    *out=number; return true;
}
HttpResponse bad(const transport::HttpRequest &r, int status, const QString &code, const QString &message) {
    return S::publicError(r,status,code,message);
}
HttpResponse output(const transport::HttpRequest &context, Action action, const Reply &reply, const QString &instanceId,bool summaryPreview,quint64 after=0) {
    const bool successful=reply.status==Status::Ok;
    const bool invalidEventCursor=action==Action::Events && reply.code=="RESYNC_REQUIRED";
    const int code=successful ? 200 : reply.status==Status::Invalid ? 422
        : reply.status==Status::Conflict || invalidEventCursor ? 409 : 503;
    if (successful && action==Action::Backup) {
        HttpResponse response; response.status=200; response.contentType="application/zip"; response.body=reply.archive;
        response.headers.push_back({"Content-Disposition","attachment; filename=forward-config.zip"}); S::disableCaching(&response); return response;
    }
    QJsonObject object{{"schemaVersion",1},{"ok",successful},{"code",reply.code},
        {"configurationSaved",reply.configurationSaved},{"runtimeState",reply.runtimeState}};
    object.insert("instanceId",instanceId);
    if (!reply.draft.isEmpty()) object.insert("draft",reply.draft);
    if(action==Action::ListDrafts&&successful)object.insert("drafts",reply.drafts);
    if(action==Action::ReadDraft&&successful&&!reply.snapshot.configuration.isEmpty())object.insert("configuration",reply.snapshot.configuration);
    if (action==Action::Import && !reply.pointFileCheck.isEmpty()) object.insert("check",reply.pointFileCheck);
    if (action==Action::Import && !reply.reimportReport.isEmpty()) object.insert("reimportReport",reply.reimportReport);
    if (!reply.detail.isEmpty()) object.insert("detail",reply.detail);
    else if (invalidEventCursor)
        object.insert("detail",QStringLiteral("续读位置已不在当前保留范围，或本机历史已重建。请从保留起点读取；未保留的旧记录无法从本站补回。"));
    else if (reply.code=="SOE_STORAGE_UNAVAILABLE")
        object.insert("detail",QStringLiteral("SOE 持久历史暂不可读。请检查本机存储状态；本次未推进游标。"));
    else if(reply.code=="LOCAL_RUNTIME_CONFIGURATION_BUDGET_EXCEEDED")
        object.insert("detail",QStringLiteral("运行配置超出 128 MiB，未保存。请减少测点或转发映射。"));
    else if(reply.code=="LOCAL_ACQUISITION_ARCHIVE_BUDGET_EXCEEDED")
        object.insert("detail",QStringLiteral("点表原件和重导资料超出 64 MiB，未保存。请检查文件中无关的工作表或大附件。"));
    else if(reply.code=="LOCAL_CONFIGURATION_BUDGET_EXCEEDED")
        object.insert("detail",QStringLiteral("运行配置和点表资料合计超出 192 MiB，未保存。"));
    if (action!=Action::ReadDraft && !reply.snapshot.sha256.isEmpty()) {
        object.insert("generation",QString::number(reply.snapshot.generation));
        object.insert("sha256",QString::fromLatin1(reply.snapshot.sha256));
    }
    if ((action==Action::Read || action==Action::Directory || action==Action::Selection || (action==Action::Preview && !summaryPreview) || action==Action::Import) && successful)
        object.insert("configuration",reply.snapshot.configuration);
    if(action==Action::Preview&&summaryPreview&&successful) {
        QJsonObject counts;
        for(auto key:{"channels","points","destinations","mappings"})
            counts[key]=reply.snapshot.configuration[key].toArray().size();
        object["counts"]=counts;
        for(auto key:{"channels","destinations"}) {
            QJsonArray list;
            for(const auto &value:reply.snapshot.configuration[key].toArray()) {
                if(list.size()>=100)break;
                const auto row=value.toObject();
                list.append(QJsonObject{{"name",row["name"]},{"address",row["address"]},{"port",row["port"]}});
            }
            object[key]=list;
        }
    }
    if ((action==Action::Catalog || action==Action::MmsModel) && successful) object.insert("catalog",reply.catalog);
    if ((action==Action::ReadMcpGrant || action==Action::SetMcpGrant) && successful)
        object.insert("grant",reply.catalog);
    if ((action==Action::Points || action==Action::Changes || action==Action::Events) && successful) {
        object.insert("points",reply.points); object.insert("streamEpoch",reply.streamEpoch);
        object.insert("nextSequence",QString::number(reply.nextSequence));
        object.insert("droppedEvents",QString::number(reply.droppedEvents));
        if (action==Action::Events) {
            const auto resumeAfter=reply.points.isEmpty()?QString::number(after):reply.points.last().toObject()["sequence"].toString();
            object.insert("resumeAfter",resumeAfter);
            object.insert("hasMore",resumeAfter.toULongLong()<reply.nextSequence-1);
        }
    }
    if (action==Action::Channels && successful) object.insert("channels",reply.points);
    if (action==Action::Status) object.insert("buffers",QJsonObject{{"soeRetained",QString::number(reply.soeRetained)},
        {"soeDropped",QString::number(reply.soeDropped)},{"soeRejected",QString::number(reply.soeRejected)},{"pointDropped",QString::number(reply.pointDropped)},
        {"soeEpoch",reply.soeEpoch},{"soeFirst",QString::number(reply.soeFirst)},{"soeNext",QString::number(reply.soeNext)}});
    if (action==Action::Status && !reply.soeContinuity.isEmpty()) object.insert("soeContinuity",reply.soeContinuity);
    if (!successful) object.insert("requestId",context.requestId);
    auto response=HttpResponse::json(object,code); S::disableCaching(&response); return response;
}
bool isWrite(Action a) { return a==Action::SetMcpGrant || a==Action::DiscardDraft || a==Action::SaveDraft || a==Action::PublishDraft || a==Action::Rebuild || a==Action::Apply || a==Action::Retry || a==Action::Import || a==Action::MmsModel || a==Action::Preview || a==Action::Restore; }
bool active(const identity::CurrentSessionResult &current) {
    if (!current.succeeded() || !current.evaluatedAtUtc.isValid() || current.evaluatedAtUtc.timeSpec()!=Qt::UTC) return false;
    const auto age=current.evaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc());
    return age>=0 && age<=2000 && current.success->user.username=="admin" && current.success->user.enabled;
}
bool mcpGrantAction(Action action) { return action==Action::ReadMcpGrant || action==Action::SetMcpGrant; }

bool canManageMcp(const identity::CurrentSessionResult &current) {
    const auto &session=*current.success;
    const identity::ResourceContext project{"local-project",{{identity::ScopeType::Project,"local-project"}}};
    const identity::AuthorizationEvaluator evaluator;
    for (const auto &binding:session.authorization.bindings) {
        const QVector<identity::RoleBinding> singleBinding{binding};
        bool allowed=true;
        for (const auto permission:{u"forward.mcp.manage",u"point.read",u"point.edit",u"channel.edit",u"forwarding.read",u"forwarding.edit"})
            allowed=allowed && evaluator.allows(session.user.userId,singleBinding,permission,project,current.evaluatedAtUtc);
        if (allowed) return true;
    }
    return false;
}
}

std::size_t LocalForwardHttpApi::bodyLimit(QStringView method, QStringView path)
{
    if (method == u"POST" && path.startsWith(u"/api/forward-local/v1/")) {
        const auto action = path.sliced(QStringView(u"/api/forward-local/v1/").size());
        if (action == u"point-table/parse") return MaximumImportBytes;
        if (action == u"backup/preview" || action == u"backup/restore") return MaximumBackupBytes;
        if (action == u"draft" || action == u"publish" || action == u"apply"
            || action == u"draft/discard" || action == u"retry") return MaximumConfigurationBytes;
    }
    return 16 * 1024 * 1024;
}

LocalForwardHttpApi::LocalForwardHttpApi(identity::BoundedAuthenticationWorker &auth, LocalForwardWorker &worker,
                                         AuthenticationHttpPolicy policy, QObject *parent, QString instanceId)
    : QObject(parent),m_auth(auth),m_worker(worker),m_policy(std::move(policy)),m_instanceId(std::move(instanceId)) {}

QFuture<HttpResponse> LocalForwardHttpApi::handle(const transport::HttpRequest &request, Action action) {
    const auto context=S::responseContext(request); const bool write=isWrite(action);
    if (request.method!=(write?"POST":"GET")) return S::ready(bad(context,405,"METHOD_INVALID",QStringLiteral("请求方法无效")));
    if (write && !S::originAllowed(request,m_policy)) return S::ready(bad(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto session=S::cookie(request,S::kSessionCookieName);
    if (session.state!=S::CookieState::Found || !S::canonicalToken(session.value)) {
        S::wipe(session.value); return S::ready(bad(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话已失效")));
    }
    if (write) {
        auto actual=request.headers.value("x-csrf-token").toLatin1(), expected=S::csrfToken(session.value);
        const bool valid=S::canonicalToken(actual) && S::constantTimeEqual(actual,expected);
        S::wipe(actual); S::wipe(expected);
        if (!valid) { S::wipe(session.value); return S::ready(bad(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败"))); }
    }
    if ((action==Action::ListDrafts || action==Action::ReadDraft || action==Action::Backup || action==Action::Read || action==Action::Directory || action==Action::Selection || action==Action::Catalog || action==Action::Status || action==Action::Points || action==Action::Changes || action==Action::Events || action==Action::Channels || action==Action::Diagnostics || action==Action::ReadMcpGrant)
        && !request.body.isEmpty()) { S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("请求内容无效"))); }
    if (action!=Action::Directory && action!=Action::ReadDraft && action!=Action::Catalog && action!=Action::Selection && action!=Action::Points && action!=Action::Changes && action!=Action::Events && action!=Action::Channels && !request.query.isEmpty()) {
        S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("请求参数无效")));
    }
    const bool largeRequest=request.body.size()>16*1024*1024 || action==Action::Backup;
    std::shared_ptr<void> largeSlot;
    if(largeRequest) {
        if(!m_largeRequestSlot->tryAcquire()) {
            S::wipe(session.value);return S::ready(bad(context,503,"WORKER_BUSY",QStringLiteral("大型配置操作正在处理，请稍后重试")));
        }
        largeSlot={m_largeRequestSlot.get(),[slot=m_largeRequestSlot](void *){slot->release();}};
    }
    QJsonObject input; qint64 expectedGeneration=0; QStringList pointIds; QString epoch; quint64 after=0;
    integration::forward_::LocalForwardPointImportRequest pointRequest;
    if (action==Action::SetMcpGrant || action==Action::DiscardDraft || action==Action::SaveDraft || action==Action::PublishDraft || action==Action::Rebuild || action==Action::Apply || action==Action::Retry || action==Action::Import || action==Action::MmsModel) {
        const auto maximum=action==Action::SetMcpGrant || action==Action::Rebuild ? 2048 : action==Action::MmsModel ? 4*1024*1024 : action==Action::Import
            ? MaximumImportBytes : MaximumConfigurationBytes;
        QJsonParseError error;
        if (!S::contentTypeIsJson(request) || request.body.isEmpty() || request.body.size()>maximum) {
            S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("请求内容无效或超出限制")));
        }
        const auto doc=QJsonDocument::fromJson(request.body,&error);
        if (error.error!=QJsonParseError::NoError || !doc.isObject()) {
            S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("请求格式无效")));
        }
        input=doc.object(); bool valid=input.value("schemaVersion")==1;
        if (action==Action::SetMcpGrant)
            valid=valid && exactKeys(input,{"schemaVersion","enabled"}) && input.value("enabled").isBool();
        if (action==Action::Apply) valid=valid && exactKeys(input,{"schemaVersion","expectedGeneration","configuration"})
            && generation(input.value("expectedGeneration"),&expectedGeneration) && input.value("configuration").isObject();
        if (action==Action::SaveDraft) valid=valid && exactKeys(input,{"schemaVersion","draftId","expectedGeneration","configuration"})
            && PowerCommForwarder::LocalForwardConfigStore::validDraftId(input.value("draftId").toString())
            && generation(input.value("expectedGeneration"),&expectedGeneration) && input.value("configuration").isObject();
        if (action==Action::PublishDraft) valid=valid && exactKeys(input,{"schemaVersion","draftId"})
            && PowerCommForwarder::LocalForwardConfigStore::validDraftId(input.value("draftId").toString());
        if (action==Action::Rebuild) valid=valid && exactKeys(input,{"schemaVersion","operationId","expectedGeneration","confirmation"})
            && PowerCommForwarder::LocalForwardConfigStore::validDraftId(input.value("operationId").toString())
            && generation(input.value("expectedGeneration"),&expectedGeneration)
            && input.value("confirmation")==QStringLiteral("重建工程");
        if(action==Action::DiscardDraft) {
            const auto hash=input.value("sha256").toString();
            valid=valid&&exactKeys(input,{"schemaVersion","draftId","expectedGeneration","sha256"})
                &&PowerCommForwarder::LocalForwardConfigStore::validDraftId(input.value("draftId").toString())
                &&generation(input.value("expectedGeneration"),&expectedGeneration)&&hash.size()==64
                &&std::all_of(hash.begin(),hash.end(),[](QChar c){return(c>='0'&&c<='9')||(c>='a'&&c<='f');});
        }
        if (action==Action::Retry) valid=valid && exactKeys(input,{"schemaVersion"});
        if(action==Action::MmsModel) {
            valid=valid && input["resource"].isObject() && (input.contains("mms")
                ? exactKeys(input,{"schemaVersion","resource","channelId","mms"}) && input["channelId"].isString() && input["mms"].isObject()
                : exactKeys(input,{"schemaVersion","resource","ied","accessPoint","report","offset"}) && input["ied"].isString()
                    && input["accessPoint"].isString() && input["report"].isString());
        }
        if (action==Action::Import && input.contains("file")) {
            valid=valid && exactKeys(input,{"schemaVersion","configuration","channelId","file"},{"reimport","resolutions","preview"})
                && (!input.contains("preview") || (!input["preview"].toObject().isEmpty()
                    && !input.contains("reimport") && !input.contains("resolutions")))
                && input.value("configuration").isObject() && input.value("channelId").isString() && input.value("file").isObject()
                && !input.value("file").toObject().isEmpty()
                && (!input.contains("reimport")||input["reimport"].isBool()) && (!input.contains("resolutions")||input["resolutions"].isObject())
                && (input["reimport"].toBool()||input["resolutions"].toObject().isEmpty());
            if(valid){pointRequest.configuration=input["configuration"].toObject();pointRequest.channelId=input["channelId"].toString();pointRequest.file=input["file"].toObject();pointRequest.preview=input["preview"].toObject();pointRequest.reimport=input["reimport"].toBool();pointRequest.resolutions=input["resolutions"].toObject();}
        } else if (action==Action::Import) {
            valid=valid && exactKeys(input,{"schemaVersion","configuration","channelId","format","contentBase64","columns"},
                {"sheetName","headerRow","generateIds","defaultTypeId","autoRecognize","ioaStart","dataEndRow"}) && input.value("configuration").isObject()
                && input.value("channelId").isString() && input.value("format").isString()
                && input.value("contentBase64").isString() && input.value("columns").isObject();
            if (input.contains("sheetName")) valid=valid && input.value("sheetName").isString();
            if (input.contains("headerRow")) valid=valid && input.value("headerRow").isDouble() && input.value("headerRow").toDouble()==input.value("headerRow").toInt();
            if (input.contains("autoRecognize")) valid=valid && input.value("autoRecognize").isBool();
            if (input.contains("ioaStart")) valid=valid && input.value("ioaStart").isDouble() && input.value("ioaStart").toDouble()==input.value("ioaStart").toInt();
            if (input.contains("dataEndRow")) valid=valid && input.value("dataEndRow").isDouble() && input.value("dataEndRow").toDouble()==input.value("dataEndRow").toInt();
            if (input.contains("generateIds")) valid=valid && input.value("generateIds").isBool();
            if (input.contains("defaultTypeId")) valid=valid && input.value("defaultTypeId").isDouble() && input.value("defaultTypeId").toDouble()==input.value("defaultTypeId").toInt();
            const auto encoded=input.value("contentBase64").toString().toLatin1();
            const auto decoded=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
            valid=valid && decoded && !encoded.isEmpty() && decoded.decoded.size()<=MaximumPointTableBytes && decoded.decoded.toBase64()==encoded;
            if (valid) {
                pointRequest.content=decoded.decoded; pointRequest.configuration=input["configuration"].toObject();
                pointRequest.channelId=input["channelId"].toString(); pointRequest.format=input["format"].toString();
                pointRequest.sheetName=input["sheetName"].toString(); pointRequest.headerRow=input["headerRow"].toInt(1);
                pointRequest.autoRecognize=input["autoRecognize"].toBool(false);
                pointRequest.ioaStart=input["ioaStart"].toInt(1);pointRequest.dataEndRow=input["dataEndRow"].toInt(0);
                pointRequest.generateIds=input["generateIds"].toBool(false); pointRequest.defaultTypeId=input["defaultTypeId"].toInt(0);
                pointRequest.columns=input["columns"].toObject();
            }
        }
        if (!valid) { S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("请求字段无效"))); }
    } else if (action==Action::Preview || action==Action::Restore) {
        if (request.body.isEmpty() || request.body.size()>MaximumBackupBytes
            || request.headers.value("content-type").trimmed().toLower()!="application/zip"
            || (action==Action::Restore && !generation(request.headers.value("x-expected-generation"),&expectedGeneration))) {
            S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("备份内容或代次无效")));
        }
    } else if (action==Action::ReadDraft || action==Action::Directory) {
        QSet<QString> seen;bool valid=true;
        for(const auto &item:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){
            if(seen.contains(item.first)){valid=false;break;}seen.insert(item.first);
            if(action==Action::ReadDraft&&item.first=="draftId")input[item.first]=item.second;
            else if(item.first==(action==Action::Directory?"includeSourceFiles":"includeConfiguration")&&item.second=="true")input[item.first]=true;
            else {valid=false;break;}
        }
        if(action==Action::ReadDraft)valid=valid&&PowerCommForwarder::LocalForwardConfigStore::validDraftId(input.value("draftId").toString());
        if(!valid){S::wipe(session.value);return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("草稿或目录参数无效")));}
    } else if (action==Action::Selection) {
        QSet<QString> seen;bool valid=true;
        for(const auto &item:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if((item.first!="generation"&&item.first!="sha256")||seen.contains(item.first)){valid=false;break;}
            seen.insert(item.first);input.insert(item.first,item.second);
        }
        qint64 gen=0;const auto hash=input.value("sha256").toString();
        valid=valid&&seen.size()==2&&generation(input.value("generation"),&gen)&&hash.size()==64
            &&std::all_of(hash.begin(),hash.end(),[](QChar c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
        if(!valid){S::wipe(session.value);return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("转发点参数无效")));}
    } else if (action==Action::Catalog) {
        const QSet<QString> allowed{"generation","sha256","channelId","destinationId","pointId","q","kind","pointType","after","limit","pageNumber","searchFields","order"};
        QSet<QString> seen; bool valid=true;
        for (const auto &item:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if (!allowed.contains(item.first) || seen.contains(item.first) || item.second.size()>1024) {valid=false;break;}
            seen.insert(item.first);input.insert(item.first,item.second);
        }
        qint64 gen=0; bool limitOk=false;const auto limit=input.value("limit").toString().toInt(&limitOk);
        const auto hash=input.value("sha256").toString();const auto kind=input.value("kind").toString();
        const auto page=input.value("pageNumber").toString(),searchFields=input.value("searchFields").toString(),pointType=input.value("pointType").toString();
        bool pageOk=false;const auto pageValue=page.toInt(&pageOk);
        valid=valid && generation(input.value("generation"),&gen) && hash.size()==64 && hash.toLatin1().size()==64
            && std::all_of(hash.begin(),hash.end(),[](QChar c){return (c>='0' && c<='9') || (c>='a' && c<='f');})
            && limitOk && limit>=1 && limit<=400 && (kind.isEmpty() || kind=="signal" || kind=="measurement" || kind=="measurementFamily" || kind=="other")
            && (pointType.isEmpty() || pointType=="single_point" || pointType=="double_point" || pointType=="analog")
            && (searchFields.isEmpty() || searchFields=="nameId")
            && (input.value("order").toString().isEmpty() || (input.value("order").toString()=="source" && page.isEmpty()))
            && (page.isEmpty() || (input.value("after").toString().isEmpty() && (page=="last" || (pageOk && pageValue>0 && pageValue<=1000000 && page==QString::number(pageValue)))));
        if (!valid) {S::wipe(session.value);return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("点表参数无效")));}
        input.insert("limit",limit);
    } else if (action==Action::Points || action==Action::Channels) {
        const QUrlQuery query(request.query); const auto items=query.queryItems(QUrl::FullyDecoded); QSet<QString> seen;
        for (const auto &item : items) {
            if (item.first!=(action==Action::Points?"pointId":"channelId") || item.second.isEmpty() || item.second.size()>128 || seen.contains(item.second)) {
                S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("点位参数无效")));
            }
            seen.insert(item.second); pointIds.append(item.second);
        }
        if (pointIds.isEmpty() || pointIds.size()>256) { S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("点位数量无效"))); }
    } else if (action==Action::Changes || action==Action::Events) {
        const auto items=QUrlQuery(request.query).queryItems(QUrl::FullyDecoded); QString sequence; bool valid=items.size()==2;
        for (const auto &item : items) {
            if (item.first=="epoch" && epoch.isEmpty()) epoch=item.second;
            else if (item.first=="after" && sequence.isEmpty()) sequence=item.second;
            else valid=false;
        }
        bool ok=false; after=sequence.toULongLong(&ok);
        valid=valid && !epoch.isEmpty() && epoch.size()<=64 && ok && QString::number(after)==sequence;
        if (!valid) { S::wipe(session.value); return S::ready(bad(context,400,"REQUEST_INVALID",QStringLiteral("点流游标无效"))); }
    }
    const bool summaryPreview=action==Action::Preview&&request.headers.value("x-forward-backup-preview")=="summary";
    auto token=QString::fromLatin1(session.value);
    auto submitted=m_auth.submit(identity::CurrentSessionRequest{token,{},false}); S::wipe(session.value);
    if (!submitted.accepted()) { S::wipe(token); return S::ready(S::unavailableResponse(context,false)); }
    return submitted.result.then(this,[this,context,action,input=std::move(input),expectedGeneration,largeSlot,
            pointRequest=std::move(pointRequest),pointIds=std::move(pointIds),epoch=std::move(epoch),after,summaryPreview,bytes=(action==Action::Preview||action==Action::Restore)?request.body:QByteArray{},token=std::move(token)](identity::CurrentSessionResult current) mutable -> QFuture<HttpResponse> {
        if (!active(current)) return S::ready(bad(context,current.outcome==identity::CurrentSessionOutcome::InvalidSession?401:503,
            current.outcome==identity::CurrentSessionOutcome::InvalidSession?"AUTH_SESSION_INVALID":"AUTH_UNAVAILABLE",QStringLiteral("登录会话无效或认证暂不可用")));
        if (mcpGrantAction(action) && !canManageMcp(current)) {
            S::wipe(token);
            return S::ready(bad(context,403,"MCP_GRANT_FORBIDDEN",QStringLiteral("当前账号无权管理 Codex 接入")));
        }
        if (action==Action::Diagnostics) {
            auto response=HttpResponse::json(PowerComm::ForwardWire::LocalMemoryLog::snapshot()); S::disableCaching(&response); return S::ready(response);
        }
        QFuture<Reply> pending;
        switch (action) {
        case Action::SaveDraft: pending=m_worker.saveDraft(input["draftId"].toString(),input["configuration"].toObject(),expectedGeneration); break;
        case Action::ReadDraft: pending=m_worker.readDraft(input["draftId"].toString(),input["includeConfiguration"].toBool()); break;
        case Action::ListDrafts: pending=m_worker.listDrafts();break;
        case Action::DiscardDraft: pending=m_worker.discardDraft(input["draftId"].toString(),expectedGeneration,input["sha256"].toString().toLatin1());break;
        case Action::PublishDraft: pending=m_worker.publishDraft(input["draftId"].toString()); break;
        case Action::Rebuild: pending=m_worker.rebuild(input["operationId"].toString(),expectedGeneration); break;
        case Action::Read: pending=m_worker.read(); break;
        case Action::Directory: pending=m_worker.readDirectory(input["includeSourceFiles"].toBool()); break;
        case Action::Selection: pending=m_worker.readSelection(input); break;
        case Action::Catalog: pending=m_worker.readCatalog(input); break;
        case Action::Status: pending=m_worker.inspect(); break;
        case Action::Apply: pending=m_worker.saveAndApply(input["configuration"].toObject(),expectedGeneration); break;
        case Action::Retry: pending=m_worker.reconcile(); break;
        case Action::MmsModel: pending=m_worker.previewMmsModel(input);break;
        case Action::Import: pending=m_worker.parsePointTable(std::move(pointRequest)); break;
        case Action::Backup: pending=m_worker.exportBackup(); break;
        case Action::Preview: pending=m_worker.previewBackup(bytes); break;
        case Action::Restore: pending=m_worker.restore(bytes,expectedGeneration); break;
        case Action::Points: pending=m_worker.readPoints(std::move(pointIds)); break;
        case Action::Changes: pending=m_worker.readChanges(std::move(epoch),after); break;
        case Action::Events: pending=m_worker.readSoe(std::move(epoch),after); break;
        case Action::Channels: pending=m_worker.readChannels(std::move(pointIds)); break;
        case Action::ReadMcpGrant: pending=m_worker.mcpGrant(); break;
        case Action::SetMcpGrant: pending=m_worker.mcpGrant(input.value("enabled").toBool(),current.success->user.userId); break;
        case Action::Diagnostics: break;
        }
        return pending.then(this,[this,context,action,summaryPreview,largeSlot,after,token=std::move(token)](const Reply &reply) mutable -> QFuture<HttpResponse> {
            auto checked=m_auth.submit(identity::CurrentSessionRequest{token,{},false}); S::wipe(token);
            if (!checked.accepted()) return S::ready(S::unavailableResponse(context,false));
            return checked.result.then(this,[context,action,reply,summaryPreview,largeSlot,after,instanceId=m_instanceId](identity::CurrentSessionResult final) {
                if (!active(final)) return bad(context,final.outcome==identity::CurrentSessionOutcome::InvalidSession?401:503,
                    final.outcome==identity::CurrentSessionOutcome::InvalidSession?"AUTH_SESSION_INVALID":"AUTH_UNAVAILABLE",QStringLiteral("登录会话无效或认证暂不可用"));
                if (mcpGrantAction(action) && !canManageMcp(final))
                    return bad(context,403,"MCP_GRANT_FORBIDDEN",QStringLiteral("当前账号无权管理 Codex 接入"));
                return output(context,action,reply,instanceId,summaryPreview,after);
            });
        }).unwrap();
    }).unwrap();
}
}
