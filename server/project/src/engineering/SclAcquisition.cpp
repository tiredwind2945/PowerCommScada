#include "powercommscada/project/SclAcquisition.h"

#include <QCryptographicHash>
#include <QDomDocument>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <algorithm>
#include <memory>

namespace powercommscada::project {
namespace {
const QString sclNamespace = QStringLiteral("http://www.iec.ch/61850/2003/SCL");
constexpr int maxDevices = 4096, maxXmlNodes = 3000000, maxLeaves = 100000;
constexpr qsizetype fragmentLimit = 8 * 1024 * 1024, templatesLimit = 48 * 1024 * 1024;
struct Fragment {
    QByteArray xml;
    QSet<QString> uses;
};

QString attribute(const QXmlStreamReader &reader, QStringView name) {
    return reader.attributes().value(name).toString();
}

QString nodeName(const QDomElement &e) {
    return e.attribute("prefix") + e.attribute("lnClass") + e.attribute("inst");
}

QString memberReference(const QDomElement &e) {
    QString result = e.attribute("prefix") + e.attribute("lnClass") + e.attribute("lnInst")
        + '$' + e.attribute("fc") + '$' + e.attribute("doName");
    if (!e.attribute("daName").isEmpty()) result += '$' + e.attribute("daName");
    return result.replace('.', '$');
}

QString pointType(const QString &basic, const QString &fc) {
    if (fc == "ST" && basic == "BOOLEAN") return "single_point";
    if (fc == "ST" && basic == "Dbpos") return "double_point";
    static const QSet<QString> integers{"INT8","INT16","INT24","INT32","INT64","INT8U","INT16U","INT24U","INT32U"};
    if (fc == "MX" && integers.contains(basic)) return "integer";
    if (fc == "MX" && basic == "FLOAT32") return "analog";
    return {};
}

struct Leaf { QString ref, type, fc, label; };
bool expand(const QHash<QString,QDomElement> &types, const QString &type, const QString &path,
            const QString &fc, QVector<Leaf> &leaves, int &budget, QSet<QString> &visiting) {
    if (!types.contains(type) || visiting.contains(type) || visiting.size() >= 32) return false;
    visiting.insert(type);
    for (auto e = types.value(type).firstChildElement(); !e.isNull(); e = e.nextSiblingElement()) {
        if (--budget < 0) return false;
        const auto tag = e.tagName(), name = e.attribute("name");
        if (tag != "DA" && tag != "BDA" && tag != "SDO") continue;
        const auto childFc = e.attribute("fc", fc);
        if (!childFc.isEmpty() && childFc != "ST" && childFc != "MX") continue;
        if (name.isEmpty() || e.hasAttribute("count")) continue;
        const QString childPath = path + '$' + name;
        if (tag == "SDO" || e.attribute("bType") == "Struct") {
            if (!expand(types,e.attribute("type"),childPath,childFc,leaves,budget,visiting)) return false;
        } else {
            leaves.append({childPath,e.attribute("bType"),childFc,e.attribute("desc",name)});
        }
    }
    visiting.remove(type);
    return true;
}

void catalogSelection(SclAcquisitionCatalog &out) {
    QDomDocument doc;
    if (!doc.setContent(out.runtimeXml)) { out.error = QStringLiteral("装置模型 XML 无效"); return; }
    const auto root = doc.documentElement();
    QHash<QString,QDomElement> types;
    for (auto e=root.firstChildElement("DataTypeTemplates").firstChildElement(); !e.isNull(); e=e.nextSiblingElement())
        types.insert(e.attribute("id"),e);
    const auto ied = root.firstChildElement("IED");
    const auto server = ied.firstChildElement("AccessPoint").firstChildElement("Server");
    QMap<QString,QString> domains;
    for (auto ld=server.firstChildElement("LDevice"); !ld.isNull(); ld=ld.nextSiblingElement("LDevice")) {
        const auto inst=ld.attribute("inst");
        if (domains.contains(inst)) {out.error=QStringLiteral("逻辑设备实例重复"); return;}
        domains.insert(inst,ld.attribute("ldName",ied.attribute("name")+inst));
    }
    QHash<QString,QStringList> coverage;
    QSet<QString> reportKeys;
    int membershipCount=0;
    for (auto ld=server.firstChildElement("LDevice"); !ld.isNull(); ld=ld.nextSiblingElement("LDevice")) {
        const auto domain=domains.value(ld.attribute("inst"));
        for (auto ln=ld.firstChildElement(); !ln.isNull(); ln=ln.nextSiblingElement()) {
            if (ln.tagName()!="LN0" && ln.tagName()!="LN") continue;
            QMap<QString,QDomElement> sets;
            for (auto ds=ln.firstChildElement("DataSet"); !ds.isNull(); ds=ds.nextSiblingElement("DataSet")) {
                if(sets.contains(ds.attribute("name"))) {out.error=QStringLiteral("数据集名称重复");return;}
                sets.insert(ds.attribute("name"),ds);
            }
            for (auto cb=ln.firstChildElement("ReportControl"); !cb.isNull(); cb=cb.nextSiblingElement("ReportControl")) {
                const bool buffered=cb.attribute("buffered")=="true" || cb.attribute("buffered")=="1";
                const auto ref=nodeName(ln)+(buffered?"$BR$":"$RP$")+cb.attribute("name");
                const auto key=domain+'/'+ref;
                if (reportKeys.contains(key)) {out.error=QStringLiteral("报告引用重复");return;}
                reportKeys.insert(key);
                const auto ds=sets.value(cb.attribute("datSet"));
                const auto opts=cb.firstChildElement("OptFields");
                const auto flag = [&](QString name) {
                    const auto value = opts.attribute(name);
                    return value == "1" || value.compare("true",Qt::CaseInsensitive) == 0;
                };
                const bool subscribable = !ds.isNull() && !cb.attribute("rptID").isEmpty()
                    && cb.attribute("confRev").toUInt() > 0 && flag("configRef") && flag("dataSet");
                const int instances=cb.firstChildElement("RptEnabled").attribute("max","1").toInt();
                out.reports.append(QJsonObject{{"key",key},{"domain",domain},{"reference",ref},
                    {"dataset",cb.attribute("datSet")},{"confRev",cb.attribute("confRev")},{"buffered",buffered},
                    {"instances",instances},{"indexed",cb.attribute("indexed","true")!="false" && cb.attribute("indexed","true")!="0"},{"dataRef",flag("dataRef")},{"configRef",flag("configRef")},{"subscribable",subscribable}});
                for (auto m=ds.firstChildElement("FCDA"); !m.isNull(); m=m.nextSiblingElement("FCDA")) {
                    if (++membershipCount>250000) {out.error=QStringLiteral("报告成员数量超出预算");return;}
                    const auto memberDomain=domains.value(m.attribute("ldInst",ld.attribute("inst")));
                    if(memberDomain.isEmpty() || m.hasAttribute("ix")) continue;
                    coverage[memberDomain+'/'+memberReference(m)].append(key);
                }
            }
        }
    }
    const auto covering=[&](const QString &domain, QString reference) {
        QSet<QString> set;
        while(reference.count('$')>=2) {
            const auto it=coverage.constFind(domain+'/'+reference);
            if(it!=coverage.cend()) for(const auto &r:it.value()) set.insert(r);
            reference.truncate(reference.lastIndexOf('$'));
        }
        auto list=set.values();std::sort(list.begin(),list.end()); return list;
    };
    int budget=maxLeaves*4;
    QSet<QString> pointKeys;
    for (auto ld=server.firstChildElement("LDevice"); !ld.isNull(); ld=ld.nextSiblingElement("LDevice")) {
        const auto domain=domains.value(ld.attribute("inst"));
        for (auto ln=ld.firstChildElement(); !ln.isNull(); ln=ln.nextSiblingElement()) {
            if (ln.tagName()!="LN0" && ln.tagName()!="LN") continue;
            const auto lnType=types.value(ln.attribute("lnType"));
            QHash<QString,QString> descriptions;
            for(auto doi=ln.firstChildElement("DOI");!doi.isNull();doi=doi.nextSiblingElement("DOI"))
                descriptions.insert(doi.attribute("name"),doi.attribute("desc"));
            for(auto obj=lnType.firstChildElement("DO");!obj.isNull();obj=obj.nextSiblingElement("DO")) {
                if(obj.hasAttribute("count")) continue;
                QVector<Leaf> leaves;QSet<QString> visiting;
                if(!expand(types,obj.attribute("type"),obj.attribute("name"),{},leaves,budget,visiting)) {
                    out.error=QStringLiteral("模板引用缺失、循环或展开超过预算");return;
                }
                QHash<QString,QString> companions;
                for(const auto &leaf:leaves) if(leaf.type=="Quality" || leaf.type=="Timestamp") {
                    const auto key=leaf.fc+'/'+leaf.ref.left(leaf.ref.lastIndexOf('$'))+'/'+leaf.type;
                    if(companions.contains(key)) companions[key].clear(); else companions.insert(key,leaf.ref);
                }
                for(const auto &leaf:leaves) {
                    const auto type=pointType(leaf.type,leaf.fc);
                    if(type.isEmpty()) continue;
                    const auto prefix=nodeName(ln)+'$'+leaf.fc+'$', ref=prefix+leaf.ref;
                    const auto key=domain+'/'+ref;
                    if(pointKeys.contains(key)||pointKeys.size()>=maxLeaves){out.error=QStringLiteral("对象引用重复或测点数量超出预算");return;}
                    pointKeys.insert(key);
                    auto reportList=covering(domain,ref);
                    QJsonObject point{{"key",key},{"domain",domain},{"reference",ref},{"type",type},
                        {"name",descriptions.value(obj.attribute("name"))},{"reports",QJsonArray::fromStringList(reportList)}};
                    for(const auto &kind:{QString("Quality"),QString("Timestamp")}) {
                        auto parent=leaf.ref.left(leaf.ref.lastIndexOf('$'));
                        QString companion;
                        while(!parent.isEmpty()) {
                            const auto it=companions.constFind(leaf.fc+'/'+parent+'/'+kind);
                            if(it!=companions.cend()){if(!it->isEmpty())companion=prefix+*it;break;}
                            const auto pos=parent.lastIndexOf('$');if(pos<0)break;parent.truncate(pos);
                        }
                        const auto field=kind=="Quality"?"quality":"timestamp";
                        point[field]=companion;
                        point[QString::fromLatin1(field)+"Reports"]=QJsonArray::fromStringList(companion.isEmpty()?QStringList{}:covering(domain,companion));
                    }
                    out.points.append(point);
                }
            }
        }
    }
}
}

QString sclBindingId(const QString &pointId) {
    if (pointId.size()<=62) return "b-"+pointId;
    return "b-mms-"+QString::fromLatin1(QCryptographicHash::hash(pointId.toUtf8(),QCryptographicHash::Sha256).toHex().left(40));
}

QString sclPointId(const QString &channel,const QString &ied,const QString &ap,const QString &domain,const QString &reference) {
    const auto identity=QJsonDocument(QJsonArray{channel,ied,ap,domain,reference}).toJson(QJsonDocument::Compact);
    return "mms-"+QString::fromLatin1(QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex().left(40));
}

SclAcquisitionCatalog inspectStationScl(const QByteArray &bytes,const QString &ied,const QString &accessPoint) {
    SclAcquisitionCatalog out;
    const auto fail=[&](QString message){SclAcquisitionCatalog result;result.error=std::move(message);return result;};
    if(bytes.isEmpty()||bytes.size()>MaximumStationSclBytes||ied.isEmpty()!=accessPoint.isEmpty())
        return fail(QStringLiteral("SCL 文件大小或装置选择无效"));
    QXmlStreamReader reader(bytes);
    QStringList path;
    QString activeIed, activeAp, fragmentId, version, revision, release;
    QSet<QString> ieds, rootUses, currentAccessPoints;
    QMap<QString,Fragment> templates;
    Fragment selected, current;
    std::unique_ptr<QXmlStreamWriter> writer;
    qsizetype totalTemplates=0;
    int fragmentDepth=0, ignoredDepth=0, nodes=0;
    bool hasRoot=false, matched=false;
    while(!reader.atEnd()) {
        auto token=reader.readNext();
        if(token==QXmlStreamReader::DTD || token==QXmlStreamReader::EntityReference)
            return fail(QStringLiteral("SCL 不允许 DTD 或实体引用"));
        if(token==QXmlStreamReader::StartElement) {
            const auto name=reader.name().toString();
            const int depth=path.size()+1;
            if(++nodes>maxXmlNodes||depth>64||reader.attributes().size()>128) return fail(QStringLiteral("SCL XML 超出解析预算"));
            for(const auto &a:reader.attributes())if(a.value().size()>16384)return fail(QStringLiteral("SCL 属性过长"));
            if(depth==1) {
                if(name!="SCL"||(!reader.namespaceUri().isEmpty()&&reader.namespaceUri()!=sclNamespace))return fail(QStringLiteral("文件根元素不是 IEC 61850 SCL"));
                hasRoot=true;version=attribute(reader,u"version");revision=attribute(reader,u"revision");release=attribute(reader,u"release");
            }
            if(!ignoredDepth && (name=="Private" || (!reader.namespaceUri().isEmpty()&&reader.namespaceUri()!=sclNamespace)))ignoredDepth=depth;
            if(!ignoredDepth && depth==2 && name=="IED") {
                activeIed=attribute(reader,u"name");
                if(activeIed.isEmpty()||ieds.contains(activeIed)||ieds.size()>=maxDevices)return fail(QStringLiteral("IED 名称为空、重复或数量超限"));
                ieds.insert(activeIed);currentAccessPoints.clear();
            }
            if(!ignoredDepth && depth==3 && path.last()=="IED" && name=="AccessPoint") {
                activeAp=attribute(reader,u"name");
                if(activeAp.isEmpty()||activeAp.size()>128||currentAccessPoints.contains(activeAp))return fail(QStringLiteral("接入点名称为空、重复或过长"));
                currentAccessPoints.insert(activeAp);
                if(out.devices.size()>=maxDevices*4)return fail(QStringLiteral("接入点数量超限"));
                out.devices.append(QJsonObject{{"ied",activeIed},{"accessPoint",activeAp}});
                if(!ied.isEmpty() && activeIed==ied && activeAp==accessPoint) {
                    if(matched)return fail(QStringLiteral("装置内接入点名称重复"));
                    matched=true;fragmentDepth=depth;writer=std::make_unique<QXmlStreamWriter>(&selected.xml);
                }
            }
            if(!ignoredDepth && !ied.isEmpty() && depth==3 && path.last()=="DataTypeTemplates") {
                fragmentId=attribute(reader,u"id");
                if(fragmentId.isEmpty()||templates.contains(fragmentId)||templates.size()>=100000)return fail(QStringLiteral("模板身份缺失、重复或超限"));
                current={};fragmentDepth=depth;writer=std::make_unique<QXmlStreamWriter>(&current.xml);
            }
            if(!ignoredDepth && writer) {
                writer->writeStartElement(name);
                for(const auto &a:reader.attributes())if(a.namespaceUri().isEmpty())writer->writeAttribute(a.name().toString(),a.value().toString());
                if(fragmentId.isEmpty() && (name=="LN"||name=="LN0"))rootUses.insert(attribute(reader,u"lnType"));
                if(!fragmentId.isEmpty() && depth>fragmentDepth && reader.attributes().hasAttribute("type"))current.uses.insert(attribute(reader,u"type"));
            }
            path.append(name);
        } else if(token==QXmlStreamReader::Characters && writer && !ignoredDepth && !reader.isWhitespace()) {
            writer->writeCharacters(reader.text().toString());
        } else if(token==QXmlStreamReader::EndElement) {
            if(writer && !ignoredDepth) {
                writer->writeEndElement();
                if(path.size()==fragmentDepth) {
                    writer.reset();
                    if(!fragmentId.isEmpty()) {
                        totalTemplates+=current.xml.size();
                        if(totalTemplates>templatesLimit)return fail(QStringLiteral("数据模板总量超限"));
                        templates.insert(fragmentId,std::move(current));fragmentId.clear();
                    }
                }
            }
            if(path.size()==ignoredDepth)ignoredDepth=0;
            path.removeLast();
        }
        if(selected.xml.size()>fragmentLimit || current.xml.size()>fragmentLimit)return fail(QStringLiteral("单装置或模板超过解析预算"));
    }
    if(reader.hasError()||!hasRoot||out.devices.isEmpty())return fail(QStringLiteral("SCL 文档不完整或没有 IED 接入点"));
    if(ied.isEmpty())return out;
    if(!matched)return fail(QStringLiteral("SCL 中找不到所选 IED 接入点"));
    QStringList todo=rootUses.values();QSet<QString> included;
    qsizetype templateBytes=0;
    while(!todo.isEmpty()) {
        const auto id=todo.takeLast();if(included.contains(id))continue;
        const auto it=templates.constFind(id);
        if(it==templates.cend())return fail(QStringLiteral("缺少引用的模板 %1").arg(id));
        included.insert(id);todo.append(it->uses.values());
        templateBytes+=it->xml.size();if(templateBytes+selected.xml.size()>fragmentLimit)return fail(QStringLiteral("装置运行模型超过解析预算"));
    }
    // Programmatically escape metadata and retain the original FCDA sibling order.
    QByteArray prefix;QXmlStreamWriter xml(&prefix);xml.writeStartElement("SCL");xml.writeDefaultNamespace(sclNamespace);
    if(!version.isEmpty())xml.writeAttribute("version",version);
    if(!revision.isEmpty())xml.writeAttribute("revision",revision);
    if(!release.isEmpty())xml.writeAttribute("release",release);
    xml.writeEmptyElement("Header");xml.writeAttribute("id","PowerComm");xml.writeStartElement("IED");xml.writeAttribute("name",ied);xml.writeCharacters({});
    out.runtimeXml=prefix+selected.xml+"</IED><DataTypeTemplates>";
    for(auto it=templates.cbegin();it!=templates.cend();++it)if(included.contains(it.key()))out.runtimeXml+=it->xml;
    out.runtimeXml+="</DataTypeTemplates></SCL>";
    catalogSelection(out);
    return out;
}
}

#include <QtEndian>
#include <zlib.h>

namespace powercommscada::project {
QByteArray unpackStationScl(const QJsonObject &resource, QString *error) {
    const auto reject=[&](){if(error)*error=QStringLiteral("SCL 原件大小、摘要或压缩数据无效");return QByteArray{};};
    const auto size=resource["bytes"].toInteger(-1);
    if(size<=0 || size>MaximumStationSclBytes || resource["packed"].toString().size()>MaximumStationSclBytes*4/3+1024) return reject();
    const auto encoded=resource["packed"].toString().toLatin1();
    const auto data=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if(data.size()<=4 || data.toBase64()!=encoded || qFromBigEndian<quint32>(data.constData())!=quint32(size))return reject();
    QByteArray bytes(size,Qt::Uninitialized);
    uLongf written=size;uLong consumed=data.size()-4;
    if(uncompress2(reinterpret_cast<Bytef*>(bytes.data()),&written,reinterpret_cast<const Bytef*>(data.constData()+4),&consumed)!=Z_OK
        || written!=uLong(size)||consumed!=uLong(data.size()-4)||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=resource["sha256"].toString().toLatin1())return reject();
    return bytes;
}

SclAcquisitionSelection selectSclPoints(const QJsonObject &source,const QJsonObject &originals) {
    SclAcquisitionSelection selection;
    const auto options=source["mms"].toObject();
    const QString ied=options["ied"].toString(),ap=options["accessPoint"].toString(),sha=options["sha256"].toString();
    const auto original=originals.value(sha).toObject();
    if(original["sha256"]!=sha || ied.isEmpty() || ap.isEmpty()){selection.error=QStringLiteral("请选择已核验的 SCL 原件、IED 和接入点");return selection;}
    const auto bytes=unpackStationScl(original,&selection.error);
    if(bytes.isEmpty())return selection;
    const auto catalog=inspectStationScl(bytes,ied,ap);
    if(!catalog.error.isEmpty()){selection.error=catalog.error;return selection;}
    QSet<QString> reportKeys,pointKeys;
    for(const auto &v:options["reports"].toArray())reportKeys.insert(v.toString());
    for(const auto &v:options["points"].toArray())pointKeys.insert(v.toString());
    if(reportKeys.isEmpty()||pointKeys.isEmpty()||reportKeys.size()!=options["reports"].toArray().size()||pointKeys.size()!=options["points"].toArray().size()){
        selection.error=QStringLiteral("请选择不重复的报告和测点");return selection;
    }
    for (const auto &value : catalog.reports) {
        const auto report = value.toObject();
        if (!reportKeys.contains(report["key"].toString())) continue;
        if (!report["subscribable"].toBool()) {
            selection.error = QStringLiteral("报告缺少有效的 RptID、DataSet 或 ConfRev：%1").arg(report["key"].toString());
            return selection;
        }
        selection.reports.append(report);
    }
    for(const auto &v:catalog.points) {
        auto p=v.toObject(); if(!pointKeys.contains(p["key"].toString()))continue;
        const auto covered=[&](QString field){for(const auto &r:p[field].toArray())if(reportKeys.contains(r.toString()) && p["reports"].toArray().contains(r))return true;return false;};
        if(!covered("reports")){selection.error=QStringLiteral("测点未被所选报告覆盖：%1").arg(p["key"].toString());return selection;}
        if(!covered("qualityReports"))p["quality"]="";
        if(!covered("timestampReports"))p["timestamp"]="";
        p["id"]=sclPointId(source["channelId"].toString(),ied,ap,p["domain"].toString(),p["reference"].toString());
        selection.points.append(p);
    }
    if(selection.reports.size()!=reportKeys.size() || selection.points.size()!=pointKeys.size()){selection.error=QStringLiteral("所选报告或测点已从 SCL 移除");return selection;}
    // Bind the actual RCB object allocated to this client. The station original
    // and the catalog keep the manufacturer's base ReportControl name.
    QDomDocument runtime;
    if(!runtime.setContent(catalog.runtimeXml)){selection.error=QStringLiteral("运行模型无效");return selection;}
    const auto instances=options["reportInstances"].toObject();
    for(int i=0;i<selection.reports.size();++i){
        auto report=selection.reports.at(i).toObject();
        const auto key=report["key"].toString();
        const int slot=instances[key].toInt();
        if(!slot && report["instances"].toInt()>1){selection.error=QStringLiteral("请选择现场分配的报告实例：%1").arg(key);return selection;}
        if(!slot)continue;
        if(!report["indexed"].toBool()||slot<1||slot>qMin(99,report["instances"].toInt())){
            selection.error=QStringLiteral("报告实例号超出模型范围：%1").arg(key);return selection;
        }
        const auto suffix=QString::number(slot).rightJustified(2,'0');
        const auto controls=runtime.elementsByTagName("ReportControl");
        bool changed=false;
        for(int j=0;j<controls.size();++j){
            auto cb=controls.at(j).toElement();
            const auto ln=cb.parentNode().toElement(),ld=ln.parentNode().toElement();
            const auto domain=ld.attribute("ldName",ied+ld.attribute("inst"));
            const auto buffered=cb.attribute("buffered")=="true"||cb.attribute("buffered")=="1";
            if(domain+'/'+nodeName(ln)+(buffered?"$BR$":"$RP$")+cb.attribute("name")!=key)continue;
            cb.setAttribute("name",cb.attribute("name")+suffix);cb.setAttribute("indexed","false");changed=true;break;
        }
        if(!changed){selection.error=QStringLiteral("报告实例无法与装置模型对齐");return selection;}
        report["reference"]=report["reference"].toString()+suffix;selection.reports[i]=report;
    }
    selection.runtimeXml=instances.isEmpty()?catalog.runtimeXml:runtime.toByteArray(-1);
    return selection;
}
}
