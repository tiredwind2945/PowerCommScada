#include "LocalForwardMcpPlan.h"
#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"

#include <QCollator>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QUuid>
#include <algorithm>
#include <tuple>

namespace powercommscada::app::forward_mcp {
namespace {
using Store = PowerCommForwarder::LocalForwardConfigStore;
using integration::forward_::importLocalForwardPoints;
using integration::forward_::buildLocalForwardRuntimeModel;
constexpr int MaximumIoa = 0xffffff;
constexpr int MaximumRegister = 65535;
constexpr int MaximumMcpMappings = 200000;

void issue(Plan &plan, const QString &code, QJsonObject context = {}) {
    context.insert("code",code);
    plan.issues.append(context);
}

bool integer(const QJsonValue &value, int low, int high) {
    const int number=value.toInt(-1);
    return number>=low && number<=high && value.toDouble(-1)==number;
}

bool keys(const QJsonObject &value, const QSet<QString> &allowed) {
    for (const auto &key:value.keys()) if (!allowed.contains(key)) return false;
    return true;
}

QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString stableKey(const QByteArray &value) {
    return QString::fromLatin1(QCryptographicHash::hash(value,QCryptographicHash::Sha256).toHex().left(40));
}

QJsonObject fileInfo(const File &file) {
    return {{"fileId",file.id},{"name",file.name},{"sha256",file.sha256},{"size",file.bytes.size()}};
}

QString filenameIp(const QString &name) {
    static const QRegularExpression pattern(QStringLiteral(R"((?<![0-9.])(?:[0-9]{1,3}\.){3}[0-9]{1,3}(?![0-9.]))"));
    auto matches=pattern.globalMatch(QFileInfo(name).completeBaseName());
    QSet<QString> found;
    while (matches.hasNext()) {
        const QHostAddress address(matches.next().captured());
        if (address.protocol()==QAbstractSocket::IPv4Protocol) found.insert(address.toString());
    }
    return found.size()==1 ? *found.begin() : QString{};
}

QString sourceKey(const QJsonObject &channel) {
    return QHostAddress(channel.value("address").toString()).toString()+u'|'
        +QString::number(channel.value("port").toInt())+u'|'
        +QString::number(channel.value("commonAddress").toInt());
}

QList<File> orderedFiles(const QList<File> &files, const QJsonArray &order, Plan &plan) {
    auto sorted=files;
    if (order.isEmpty()) {
        QCollator collator(QLocale(QLocale::English));
        collator.setNumericMode(true);
        std::sort(sorted.begin(),sorted.end(),[&](const File &a,const File &b) {
            const auto comparison=collator.compare(a.name,b.name);
            return comparison==0 ? a.name<b.name : comparison<0;
        });
        for (qsizetype i=1;i<sorted.size();++i) {
            if (sorted[i-1].name==sorted[i].name) issue(plan,"FILE_ORDER_REQUIRED",fileInfo(sorted[i]));
        }
    } else {
        QHash<QString,File> remaining;
        for (const auto &file:files) remaining.insert(file.id,file);
        sorted.clear();
        for (const auto &entry:order) {
            const auto id=entry.toString();
            if (!remaining.contains(id)) { issue(plan,"FILE_ORDER_INVALID"); return {}; }
            sorted.append(remaining.take(id));
        }
        if (!remaining.isEmpty()) issue(plan,"FILE_ORDER_INVALID");
    }
    return sorted;
}

QJsonObject fileInput(const File &file,const QJsonObject &spec,const QString &fileId) {
    const bool automatic=spec.value("autoRecognize").toBool(
        spec.value("mapping").toObject().isEmpty() && spec.value("defaults").toObject().isEmpty());
    QJsonObject input{{"fileId",fileId},{"name",file.name},{"format",QFileInfo(file.name).suffix().toLower()},
        {"contentBase64",QString::fromLatin1(file.bytes.toBase64())},{"sha256",file.sha256},
        {"sheetName",spec.value("sheetName").toString()},{"headerRow",spec.value("headerRow").toInt(1)},
        {"mapping",spec.value("mapping").toObject()},{"defaults",spec.value("defaults").toObject()},
        {"autoRecognize",automatic}};
    for (const auto &key:{QStringLiteral("ioaStart"),QStringLiteral("dataEndRow")})
        if (spec.contains(key)) input.insert(key,spec.value(key));
    return input;
}

QStringList importFiles(QJsonObject &config,const QList<File> &files,const QJsonObject &args,
                        Plan &plan,QElapsedTimer &clock) {
    const auto sorted=orderedFiles(files,args.value("fileOrder").toArray(),plan);
    QSet<QString> fileIds;
    for (const auto &file:files) fileIds.insert(file.id);
    QHash<QString,QJsonObject> specs;
    for (const auto &entry:args.value("sources").toArray()) {
        const auto spec=entry.toObject();
        const auto id=spec.value("fileId").toString();
        if (!fileIds.contains(id) || specs.contains(id) ||
            !keys(spec,{"fileId","address","port","commonAddress","timeZone","sheetName","headerRow",
                        "mapping","defaults","autoRecognize","ioaStart","dataEndRow"})) {
            issue(plan,"SOURCE_SPEC_INVALID",{{"fileId",id}});
        } else {
            specs.insert(id,spec);
        }
    }
    if (!plan.issues.isEmpty()) {
        for (const auto &file:files) plan.files.append(fileInfo(file));
        return {};
    }

    QHash<QString,QList<QJsonObject>> endpoints;
    auto channels=config.value("channels").toArray();
    auto points=config.value("points").toArray();
    QHash<QString,int> pointCounts;
    for (const auto &entry:points) ++pointCounts[entry.toObject().value("channelId").toString()];
    for (const auto &entry:channels) {
        const auto channel=entry.toObject();
        endpoints[sourceKey(channel)].append(channel);
    }

    QStringList order;
    QSet<QString> seenEndpoints;
    qsizetype estimatedBytes=QJsonDocument(config).toJson(QJsonDocument::Compact).size();
    for (const auto &file:sorted) {
        if (clock.hasExpired(180000)) { issue(plan,"PREPARE_TIMEOUT"); return {}; }
        auto info=fileInfo(file);
        const auto spec=specs.value(file.id);
        auto address=spec.value("address").toString();
        if (address.isEmpty() && args.value("useFilenameIp").toBool()) address=filenameIp(file.name);
        const QHostAddress ip(address);
        const auto port=spec.value("port").toInt(2404);
        const auto ca=spec.value("commonAddress").toInt(1);
        const auto zone=spec.value("timeZone").toString("UTC");
        if (ip.isNull() || !ip.scopeId().isEmpty() ||
            (spec.contains("port") && !integer(spec.value("port"),1,65535)) ||
            (spec.contains("commonAddress") && !integer(spec.value("commonAddress"),1,65535)) ||
            !QTimeZone::isTimeZoneIdAvailable(zone.toUtf8())) {
            issue(plan,"SOURCE_ADDRESS_REQUIRED",info);

            // Even without a source address, give Codex the bounded check and
            // column/sample information it needs to suggest a mapping.
            const auto id="channel-"+uuid();
            const auto input=fileInput(file,spec,file.id);
            const QJsonObject temporary{{"schemaVersion",1},{"channels",QJsonArray{
                QJsonObject{{"id",id},{"protocol","iec104"}}}},{"points",QJsonArray{}},
                {"destinations",QJsonArray{}},{"mappings",QJsonArray{}}};
            integration::forward_::LocalForwardPointImportRequest request;
            request.configuration=temporary;request.channelId=id;request.file=input;
            const auto checked=importLocalForwardPoints(request);
            if (!checked.check.isEmpty()) info.insert("check",checked.check);
            plan.files.append(info);
            continue;
        }

        const auto name=QFileInfo(file.name).completeBaseName().left(128);
        QJsonObject channel{{"name",name.isEmpty()?file.name.left(128):name},{"enabled",true},
            {"protocol","iec104"},{"address",ip.toString()},{"port",port},{"commonAddress",ca},{"timeZone",zone}};
        const auto endpoint=sourceKey(channel);
        const auto id="channel-"+stableKey(endpoint.toUtf8());
        channel.insert("id",id);
        info.insert("address",ip.toString());
        const auto existing=endpoints.value(endpoint);
        if (seenEndpoints.contains(endpoint) || existing.size()>1) {
            issue(plan,"SOURCE_ENDPOINT_DUPLICATE",info);
            plan.files.append(info);
            continue;
        }
        seenEndpoints.insert(endpoint);
        if (!existing.isEmpty()) {
            const auto previous=existing.first();
            const auto original=previous.value("pointTable").toObject().value("file").toObject();
            const auto requested=fileInput(file,spec,original.value("fileId").toString());
            // File forwarding may use an opaque upload ID. Reuse is based on
            // the exact source bytes and any explicitly provided options.
            bool same=original.value("sha256")==file.sha256;
            for (const auto &key:requested.keys())
                if (spec.contains(key) && requested.value(key)!=original.value(key)) same=false;
            if (spec.contains("timeZone") && previous.value("timeZone")!=zone) same=false;
            if (!same) {
                issue(plan,"SOURCE_ALREADY_CONFIGURED",info);
            } else {
                const auto channelId=previous.value("id").toString();
                info.insert("channelId",channelId); info.insert("points",pointCounts.value(channelId));
                info.insert("reused",true); order.append(channelId);
            }
            plan.files.append(info);
            continue;
        }

        const auto input=fileInput(file,spec,file.id);
        const QJsonObject temporary{{"schemaVersion",1},{"channels",QJsonArray{channel}},{"points",QJsonArray{}},
            {"destinations",QJsonArray{}},{"mappings",QJsonArray{}}};
        integration::forward_::LocalForwardPointImportRequest request;
        request.configuration=temporary; request.channelId=id; request.file=input; request.reimport=true;
        const auto imported=importLocalForwardPoints(request);
        if (!imported.ok()) {
            auto evidence=info;
            evidence.insert("message",imported.message);
            issue(plan,imported.code,evidence);
            const auto diagnostics=imported.reimportReport.value("issues").toArray();
            for (qsizetype n=0;n<qMin<qsizetype>(20,diagnostics.size());++n) {
                auto row=diagnostics[n].toObject();
                row.insert("fileId",file.id); row.insert("name",file.name);
                plan.issues.append(row);
            }
            request.reimport=false;
            const auto check=importLocalForwardPoints(request).check;
            if (!check.isEmpty()) info.insert("check",check);
            plan.files.append(info);
            continue;
        }
        estimatedBytes+=QJsonDocument(imported.configuration).toJson(QJsonDocument::Compact).size();
        if (estimatedBytes>64*1024*1024) { issue(plan,"DRAFT_SIZE_LIMIT",info); return {}; }
        channels.append(imported.configuration.value("channels").toArray().first());
        for (const auto &point:imported.configuration.value("points").toArray()) points.append(point);
        order.append(id);
        info.insert("channelId",id); info.insert("points",imported.count); info.insert("reused",false);
        plan.files.append(info);
    }
    config.insert("channels",channels); config.insert("points",points);
    return order;
}

struct Point {
    QJsonObject value, origin;
    QString id() const { return value.value("id").toString(); }
    int sheetOrder() const { return value.value("sourceSheetOrder").toInt(); }
    int rowOrder() const { return value.value("sourceOrder").toInt(); }
    QJsonObject evidence() const {
        auto result=origin;
        result.insert("pointId",id());
        result.insert("name",value.value("name"));
        result.insert("type",value.value("type"));
        return result;
    }
};

QList<Point> selectPoints(const QJsonObject &config,const QStringList &order,const QJsonObject &rule,Plan &plan) {
    QHash<QString,QJsonObject> channels;
    for (const auto &entry:config.value("channels").toArray()) {
        const auto channel=entry.toObject();
        channels.insert(channel.value("id").toString(),channel);
    }
    QHash<QString,QList<Point>> groups;
    for (const auto &id:order) {
        const auto channel=channels.value(id);
        if (channel.value("pointTable").toObject().isEmpty())
            issue(plan,"SOURCE_ORDER_UNAVAILABLE",{{"channelId",id}});
        groups.insert(id,{});
    }
    if (!plan.issues.isEmpty()) return {};

    const auto name=rule.value("nameContains").toString();
    const auto types=rule.value("pointTypes").toArray();
    for (const auto &entry:config.value("points").toArray()) {
        const auto point=entry.toObject();
        const auto channelId=point.value("channelId").toString();
        auto group=groups.find(channelId);
        if (group==groups.end() || (!types.isEmpty() && !types.contains(point.value("type"))) ||
            !point.value("name").toString().contains(name,Qt::CaseInsensitive)) continue;
        const auto channel=channels.value(channelId);
        const auto table=channel.value("pointTable").toObject();
        const auto file=table.value("file").toObject();
        const auto origin=table.value("generated").toObject().value("origins").toObject()
            .value(point.value("id").toString()).toObject();
        const QJsonObject evidence{{"fileId",file.value("fileId")},{"fileName",file.value("name")},
            {"sheet",point.value("sourceSheet")},{"row",origin.value("row")},{"channelId",channelId},
            {"sourceEnabled",channel.value("enabled").toBool(true)&&point.value("enabled").toBool(true)}};
        if (!integer(point.value("sourceOrder"),1,10000) ||
            !integer(point.value("sourceSheetOrder"),1,10000) || !integer(origin.value("row"),1,11000)) {
            if (plan.issues.size()<100) issue(plan,"SOURCE_ORDER_UNAVAILABLE",evidence);
            continue;
        }
        group->append({point,evidence});
    }
    if (!plan.issues.isEmpty()) return {};

    QList<Point> result;
    QJsonArray counts;
    const bool perFile=rule.value("mode")=="perFile";
    const int count=rule.value("count").toInt();
    qsizetype shortfall=0;
    for (const auto &id:order) {
        auto &group=groups[id];
        std::sort(group.begin(),group.end(),[](const Point &a,const Point &b) {
            return std::make_tuple(a.sheetOrder(),a.rowOrder())<std::make_tuple(b.sheetOrder(),b.rowOrder());
        });
        const auto take=qMin<qsizetype>(group.size(),perFile?count:qMax<qsizetype>(0,count-result.size()));
        for (qsizetype i=0;i<take;++i) result.append(group[i]);
        const auto missing=perFile?qMax<qsizetype>(0,count-take):0;
        shortfall+=missing;
        counts.append(QJsonObject{{"channelId",id},{"available",group.size()},{"selected",take},
            {"shortfall",missing}});
    }
    plan.summary.insert("selection",QJsonObject{{"mode",rule.value("mode")},{"count",count},
        {"selected",result.size()},{"shortfall",perFile?shortfall:qMax<qsizetype>(0,count-result.size())},{"files",counts}});
    return result;
}

void generateMappings(QJsonObject &config,const QStringList &order,const QJsonObject &rule,Plan &plan) {
    const auto mode=rule.value("mode").toString();
    const auto targetId=rule.value("targetId").toString();
    if (order.isEmpty() || (mode!="perFile" && mode!="wholeBatch") || !integer(rule.value("count"),1,10000) ||
        targetId.isEmpty() || (rule.contains("startIoa") && !integer(rule.value("startIoa"),1,MaximumIoa)) ||
        !keys(rule,{"mode","count","targetId","pointTypes","nameContains","startIoa"})) {
        issue(plan,"SELECTION_INVALID"); return;
    }
    const auto types=rule.value("pointTypes").toArray();
    for (const auto &type:types)
        if (!QJsonArray{"single_point","double_point","analog","counter"}.contains(type)) {
            issue(plan,"SELECTION_TYPE_INVALID"); return;
        }
    const auto selected=selectPoints(config,order,rule,plan);
    if (!plan.issues.isEmpty()) return;
    if (selected.isEmpty()) { issue(plan,"NO_POINTS_SELECTED"); return; }
    QJsonObject destination;
    for (const auto &entry:config.value("destinations").toArray())
        if (entry.toObject().value("id")==targetId) destination=entry.toObject();
    if (destination.isEmpty() || !destination.value("enabled").toBool(true)) {
        issue(plan,destination.isEmpty()?"TARGET_NOT_FOUND":"TARGET_DISABLED",{{"targetId",targetId}});
        return;
    }
    plan.summary.insert("target",QJsonObject{{"id",targetId},{"name",destination.value("name")},
        {"protocol",destination.value("protocol")},{"address",destination.value("address")},{"port",destination.value("port")}});
    const auto protocol=destination.value("protocol").toString();
    const bool iec=protocol=="iec104Server";
    const bool modbus=protocol=="modbusTcpServer";
    const bool ev=protocol=="udpSender" && destination.value("payloadProfileId")=="ev8000.point.v1";
    if ((!iec && !modbus && protocol!="udpSender") || (!iec && rule.contains("startIoa"))) {
        issue(plan,"TARGET_PROTOCOL_INVALID"); return;
    }

    auto mappings=config.value("mappings").toArray();
    const int unit=destination.value("defaultUnitId").toInt(1);
    QHash<QString,QJsonObject> existingPoints;
    QSet<QString> duplicatePoints, udpKeys;
    QSet<int> addresses, indexes;
    QHash<QString,QSet<int>> registers;
    QHash<QString,QList<QPair<int,int>>> occupiedRanges;
    int nextIoa=1, nextIndex=1;
    QHash<QString,int> nextRegister;
    for (const auto &entry:mappings) {
        const auto mapping=entry.toObject();
        if (mapping.value("destinationId")!=targetId) continue;
        const auto id=mapping.value("pointId").toString();
        if (existingPoints.contains(id)) duplicatePoints.insert(id);
        existingPoints.insert(id,mapping);
        if (iec) {
            const auto ioa=mapping.value("address").toInt();
            addresses.insert(ioa);
            nextIoa=qMax(nextIoa,ioa+1);
        } else if (modbus && mapping.value("unitId").toInt(1)==unit) {
            const auto offset=mapping.value("address").toInt();
            const auto width=qBound(1,mapping.value("registerCount").toInt(1),MaximumRegister+1);
            if (offset>=0 && offset<=MaximumRegister)
                occupiedRanges[mapping.value("table").toString()].append({offset,qMin(offset+width,MaximumRegister+1)});
        } else if (!modbus) {
            udpKeys.insert(mapping.value("key").toString());
            indexes.insert(mapping.value("monitorIndex").toInt());
        }
    }
    for (auto it=occupiedRanges.begin();it!=occupiedRanges.end();++it) {
        std::sort(it->begin(),it->end());
        auto &used=registers[it.key()];
        int last=0;
        for (const auto &range:*it) {
            for (int i=qMax(last,range.first);i<range.second;++i) used.insert(i);
            last=qMax(last,range.second);
        }
    }
    if (rule.contains("startIoa")) nextIoa=rule.value("startIoa").toInt();

    int added=0, reused=0, rejected=0;
    for (const auto &point:selected) {
        const auto id=point.id();
        const auto kind=point.value.value("type").toString();
        const int typeId=point.value.value("typeId").toInt();
        const bool binary=kind=="single_point";
        const bool analog=kind=="analog";
        const bool doublePoint=kind=="double_point";
        const bool integerAnalog=analog && (typeId==11 || typeId==12 || typeId==35);
        auto evidence=point.evidence();
        const auto reject=[&](const QString &code) {
            ++rejected;
            if (plan.issues.size()<1000) issue(plan,code,evidence);
        };
        if (!point.origin.value("sourceEnabled").toBool() || (iec && !binary && (!analog || integerAnalog)) ||
            (ev && !binary && !analog) || (modbus && !binary && !analog && !doublePoint)) {
            reject("POINT_UNSUPPORTED");
            continue;
        }
        if (existingPoints.contains(id)) {
            const auto old=existingPoints.value(id);
            if (duplicatePoints.contains(id) || !old.value("enabled").toBool(true)) {
                reject("EXISTING_MAPPING_REVIEW");
                continue;
            }
            evidence.insert("mapping",old); evidence.insert("reused",true);
            plan.mappings.append(evidence);
            ++reused;
            continue;
        }
        if (mappings.size()>=MaximumMcpMappings) { reject("MAPPING_LIMIT"); break; }
        QJsonObject mapping{{"id","mapping-"+stableKey(QJsonDocument(QJsonArray{targetId,id}).toJson(QJsonDocument::Compact))},{"pointId",id},{"destinationId",targetId},
            {"enabled",true},{"operation","direct"},{"scale",1},{"offset",0}};
        if (iec) {
            if (nextIoa>MaximumIoa || addresses.contains(nextIoa)) {
                evidence.insert("outputAddress",nextIoa); reject("OUTPUT_IOA_CONFLICT"); continue;
            }
            const bool timed=typeId==30 || typeId==34 || typeId==36;
            mapping.insert("address",nextIoa);
            mapping.insert("typeId",binary?(timed?30:1):(timed?36:13));
            addresses.insert(nextIoa++);
        } else if (modbus) {
            const auto table=binary?QStringLiteral("discreteInput"):QStringLiteral("inputRegister");
            auto &used=registers[table];
            auto &offset=nextRegister[table];
            const int width=binary||doublePoint||integerAnalog?1:4;
            for (;offset<=MaximumRegister-width+1;++offset) {
                bool free=true;
                for (int j=0;j<width;++j) free=free&&!used.contains(offset+j);
                if (free) break;
            }
            if (offset>MaximumRegister-width+1) { reject("MODBUS_ADDRESS_EXHAUSTED"); continue; }
            mapping.insert("address",offset); mapping.insert("table",table);
            mapping.insert("unitId",unit); mapping.insert("registerCount",width);
            mapping.insert("valueEncoding",binary?"boolean":doublePoint?"uint16":integerAnalog?"int16":"float64");
            mapping.insert("wordOrder","mostSignificantFirst"); mapping.insert("byteOrder","bigEndian");
            for (int j=0;j<width;++j) used.insert(offset+j);
            offset+=width;
        } else {
            if (udpKeys.contains(id)) { reject("UDP_KEY_CONFLICT"); continue; }
            mapping.insert("key",id);
            if (ev) {
                while (indexes.contains(nextIndex)) ++nextIndex;
                if (nextIndex>MaximumRegister) { reject("EV8000_INDEX_EXHAUSTED"); continue; }
                mapping.insert("monitorIndex",nextIndex);
                indexes.insert(nextIndex++);
            }
            udpKeys.insert(id);
        }
        evidence.insert("mapping",mapping); evidence.insert("reused",false);
        plan.mappings.append(evidence);
        mappings.append(mapping);
        ++added;
    }
    plan.summary.insert("addedMappings",added);
    plan.summary.insert("reusedMappings",reused);
    plan.summary.insert("rejectedMappings",rejected);
    if (plan.issues.isEmpty()) config.insert("mappings",mappings);
}
}

Plan prepare(Store::Snapshot snapshot,const QList<File> &files,const QJsonObject &arguments) {
    QElapsedTimer clock;
    clock.start();
    Plan plan;
    plan.generation=snapshot.generation;
    const auto originalChannels=snapshot.configuration.value("channels").toArray().size();
    const auto originalPoints=snapshot.configuration.value("points").toArray().size();
    auto config=std::move(snapshot.configuration);
    auto order=importFiles(config,files,arguments,plan,clock);
    QSet<QString> included(order.begin(),order.end());
    for (const auto &value:arguments.value("channelIds").toArray()) {
        const auto id=value.toString();
        if (id.isEmpty() || included.contains(id)) { issue(plan,"CHANNEL_ORDER_INVALID"); break; }
        included.insert(id); order.append(id);
    }
    if (plan.issues.isEmpty() && arguments.contains("selection"))
        generateMappings(config,order,arguments.value("selection").toObject(),plan);
    qsizetype originals=0;
    const auto channels=config.value("channels").toArray();
    for (const auto &entry:channels) {
        const auto encoded=entry.toObject().value("pointTable").toObject().value("file").toObject()
            .value("contentBase64").toString();
        originals+=encoded.size()/4*3-(encoded.endsWith("==")?2:encoded.endsWith("=")?1:0);
    }
    const auto points=config.value("points").toArray().size();
    plan.summary.insert("files",files.size());
    plan.summary.insert("addedChannels",channels.size()-originalChannels);
    plan.summary.insert("addedPoints",points-originalPoints);
    plan.summary.insert("configurationChannels",channels.size());
    plan.summary.insert("configurationPoints",points);
    plan.summary.insert("originalBytes",originals);
    if (channels.size()>100 || originals>40*1024*1024) issue(plan,"ACQUISITION_BUDGET_EXCEEDED");
    if (!plan.issues.isEmpty()) return plan;
    const auto validated=Store::validate(config);
    if (!validated.ok()) {
        issue(plan,"CONFIGURATION_INVALID",{{"message",validated.error}});
        return plan;
    }
    const auto model=buildLocalForwardRuntimeModel(validated.snapshot.configuration);
    if (!model.ok()) {
        issue(plan,"RUNTIME_MODEL_INVALID",{{"message",model.error}});
        return plan;
    }
    plan.configuration=validated.snapshot.configuration;
    plan.sha256=validated.snapshot.sha256;
    return plan;
}
}
