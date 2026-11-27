#include <powercomm/forwardmodel/Iec61850Resources.h>

#include <powercomm/data/parser/scdparser.h>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>
#include <functional>

namespace PowerComm::ForwardModel {
namespace {
using namespace PowerComm::App;
using PowerComm::Data::ScdParser;
using PowerComm::Data::SclDataObjectInfo;
using PowerComm::Data::SclDataAttributeInfo;
using Limits = Iec61850Resources;
AppError problem(int status, const QString &code, const QString &message) {
    return {AppErrorCode::ResourceFailure, message, {{"status", status}, {"code", code}}, {}};
}
template<typename T> AppResult<T> rejected(int status, const QString &code, const QString &message) {
    return AppResult<T>::failure(problem(status, code, message));
}
bool exactKeys(const QJsonObject &object, const QStringList &keys) {
    if (object.size() != keys.size()) return false;
    for (const auto &key : keys) if (!object.contains(key)) return false;
    return true;
}
bool fileName(const QString &name) {
    if (name.isEmpty() || name.size() > 255 || QFileInfo(name).fileName() != name
        || name.contains('/') || name.contains('\\')) return false;
    for (const auto &c : name) if (c.category() == QChar::Other_Control) return false;
    return QStringList{"scd", "icd", "cid", "scl"}.contains(QFileInfo(name).suffix().toLower());
}
AppResult<QByteArray> decode(const QString &base64) {
    constexpr qsizetype maximumEncoded = ((Limits::MaximumResourceBytes + 2) / 3) * 4;
    if (base64.size() > maximumEncoded)
        return rejected<QByteArray>(413, "RESOURCE_TOO_LARGE", "单份 SCL 资源不能超过 2 MiB。");
    static const QRegularExpression syntax("^[A-Za-z0-9+/]*={0,2}$");
    if (base64.isEmpty() || base64.size() % 4 || !syntax.match(base64).hasMatch())
        return rejected<QByteArray>(400, "INVALID_BASE64", "SCL 正文须为标准且完整的 Base64。");
    const auto encoded = base64.toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.isEmpty() || decoded.decoded.toBase64() != encoded)
        return rejected<QByteArray>(400, "INVALID_BASE64", "SCL 正文须为标准且完整的 Base64。");
    if (decoded.decoded.size() > Limits::MaximumResourceBytes)
        return rejected<QByteArray>(413, "RESOURCE_TOO_LARGE", "单份 SCL 资源不能超过 2 MiB。");
    return AppResult<QByteArray>::success(decoded.decoded);
}
struct Expansion { quint64 nodes = 0, leaves = 0, textUnits = 0; int height = 0; };
struct Edge { QString target; quint64 count = 1; bool leaf = false; quint64 nameUnits = 0, ownUnits = 0; };
struct Template { QVector<Edge> edges; };
struct Element {
    QString name;
    QMap<QString, QString> attributes;
    QString templateKey;
    quint64 xmlUnits = 0;
    QString edgeOwner;
    int edgeIndex = -1;
};
struct Guard { QMap<QString, QStringList> reportLocations; };
QString attribute(const QMap<QString, QString> &attributes, const QString &name) {
    return attributes.value(name);
}
QString reportKey(const QString &ied, const QString &ld, const QString &ln, const QString &name) {
    return ied + '\n' + ld + '\n' + ln + '\n' + name;
}
AppResult<Guard> guard(const QByteArray &bytes) {
    QXmlStreamReader xml(bytes);
    QVector<Element> stack;
    QMap<QString, Template> templates;
    QVector<QString> instances;
    Guard result;
    int nodes = 0;
    bool rootSeen = false;
    bool templatesSeen = false;
    const auto invalid = [&](const QString &code, const QString &message) {
        return rejected<Guard>(422, code, message);
    };
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference)
            return invalid("SCL_UNSAFE_XML", "SCL 不允许 DTD 或自定义实体引用。");
        if (token == QXmlStreamReader::StartElement) {
            if (++nodes > Limits::MaximumXmlNodes || stack.size() >= Limits::MaximumXmlDepth)
                return invalid("SCL_XML_LIMIT", "SCL 超过 100000 XML 节点或 64 层深度。");
            const QString name = xml.name().toString();
            QMap<QString, QString> attributes;
            quint64 xmlUnits = quint64(name.size() + 2);
            for (const auto &field : xml.attributes()) {
                if (field.value().size() > 2048)
                    return invalid("SCL_FIELD_LIMIT", "SCL 属性长度不能超过 2048 个 UTF-16 单元。");
                attributes.insert(field.qualifiedName().toString(), field.value().toString());
                xmlUnits += quint64(field.qualifiedName().size() + field.value().size() + 4);
            }
            for (const auto &declaration : xml.namespaceDeclarations()) {
                if (declaration.namespaceUri().size() > 2048)
                    return invalid("SCL_FIELD_LIMIT", "SCL 命名空间声明长度不能超过 2048 个 UTF-16 单元。");
                xmlUnits += quint64(declaration.prefix().size() + declaration.namespaceUri().size() + 8);
            }
            if (!rootSeen) {
                rootSeen = true;
                if (name != "SCL" || (!xml.namespaceUri().isEmpty()
                    && xml.namespaceUri() != "http://www.iec.ch/61850/2003/SCL"))
                    return invalid("INVALID_SCL", "资源根元素须为 SCL，命名空间须为 IEC 61850 SCL 或空。");
            }
            const QString parent = stack.isEmpty() ? QString{} : stack.last().name;
            if (QStringList{"DO", "SDO", "DA", "BDA"}.contains(name) && attributes.contains("count")) {
                const QString text = attribute(attributes, "count");
                bool ok = false;
                static const QRegularExpression number("^[0-9]+$");
                const quint64 count = text.toULongLong(&ok);
                if (!ok || !number.match(text).hasMatch() || !count || count > Limits::MaximumExpandedNodes)
                    return invalid("SCL_MODEL_LIMIT", "SCL 数组 count 非法或超过展开上限。");
                return invalid("SCL_UNSUPPORTED_ARRAY", "当前 MMS 数据接入仅支持标量，SCL 的 DO/SDO/DA/BDA 不能声明 count 数组。");
            }
            if (name == "DataTypeTemplates") {
                if (parent != "SCL" || templatesSeen)
                    return invalid("SCL_TEMPLATE_INVALID", "DataTypeTemplates 必须是唯一的 SCL 直接子元素。");
                templatesSeen = true;
            }
            const bool templateStart = parent == "DataTypeTemplates"
                && QStringList{"LNodeType", "DOType", "DAType", "EnumType"}.contains(name);
            QString templateKey;
            QString edgeOwner;
            int edgeIndex = -1;
            if (templateStart) {
                const QString id = attribute(attributes, "id");
                const QString key = name + '/' + id;
                if (id.trimmed().isEmpty() || templates.contains(key))
                    return invalid("SCL_TEMPLATE_INVALID", "SCL 模板 ID 不能为空或重复。");
                templates.insert(key, {}); templateKey = key;
            }
            // Core expands direct DA and BDA members in DAType alike. The guard
            // follows that actual traversal rather than only the SCL schema.
            if (!stack.isEmpty() && !stack.last().templateKey.isEmpty()
                && ((parent == "LNodeType" && name == "DO")
                    || (parent == "DOType" && (name == "DA" || name == "SDO"))
                    || (parent == "DAType" && (name == "BDA" || name == "DA")))) {
                quint64 count = 1;
                if (attributes.contains("count")) {
                    const QString text = attribute(attributes, "count");
                    bool ok = false;
                    static const QRegularExpression number("^[0-9]+$");
                    count = text.toULongLong(&ok);
                    if (!ok || !number.match(text).hasMatch() || !count || count > Limits::MaximumExpandedNodes)
                        return invalid("SCL_MODEL_LIMIT", "SCL 数组 count 非法或超过展开上限。");
                }
                QString target;
                if (name == "DO" || name == "SDO") target = "DOType/" + attribute(attributes, "type");
                else if (attribute(attributes, "bType") == "Struct") target = "DAType/" + attribute(attributes, "type");
                quint64 ownUnits = 1;
                for (auto it = attributes.cbegin(); it != attributes.cend(); ++it) ownUnits += quint64(it.value().size()) * 3;
                edgeOwner = stack.last().templateKey;
                edgeIndex = templates[edgeOwner].edges.size();
                templates[edgeOwner].edges.append({target, count, target.isEmpty(),
                    quint64(attribute(attributes, "name").size() + 1), ownUnits});
            }
            if ((name == "LN" || name == "LN0") && parent == "LDevice")
                instances.append("LNodeType/" + attribute(attributes, "lnType"));
            if (name == "ReportControl") {
                QString ied, ap, ld, ln;
                for (const auto &ancestor : stack) {
                    if (ancestor.name == "IED") ied = attribute(ancestor.attributes, "name");
                    if (ancestor.name == "AccessPoint") ap = attribute(ancestor.attributes, "name");
                    if (ancestor.name == "LDevice") ld = attribute(ancestor.attributes, "inst");
                    if (ancestor.name == "LN" || ancestor.name == "LN0")
                        ln = attribute(ancestor.attributes, "prefix") + attribute(ancestor.attributes, "lnClass")
                            + attribute(ancestor.attributes, "inst");
                }
                if ((parent != "LN" && parent != "LN0") || ied.isEmpty() || ap.isEmpty() || ld.isEmpty() || ln.isEmpty())
                    return invalid("INVALID_SCL", "ReportControl 必须属于明确的 IED/AP/LDevice/LN。");
                result.reportLocations[reportKey(ied, ld, ln, attribute(attributes, "name"))].append(ap);
            }
            stack.append({name, attributes, templateKey, xmlUnits, edgeOwner, edgeIndex});
        } else if (token == QXmlStreamReader::EndElement) {
            if (stack.isEmpty()) return invalid("INVALID_SCL", "SCL 元素结构无效。");
            const auto finished = stack.takeLast();
            if (finished.edgeIndex >= 0)
                templates[finished.edgeOwner].edges[finished.edgeIndex].ownUnits += finished.xmlUnits * 3;
            if (!stack.isEmpty()) stack.last().xmlUnits += finished.xmlUnits;
        } else if (token == QXmlStreamReader::Characters || token == QXmlStreamReader::Comment
                   || token == QXmlStreamReader::ProcessingInstruction) {
            if (++nodes > Limits::MaximumXmlNodes)
                return invalid("SCL_XML_LIMIT", "SCL 超过 100000 XML 节点。");
            if (!stack.isEmpty()) stack.last().xmlUnits += quint64(xml.text().size());
        }
    }
    if (xml.hasError() || !rootSeen)
        return invalid("INVALID_SCL", QString("SCL XML 解析失败，第 %1 行、第 %2 列：%3")
            .arg(xml.lineNumber()).arg(xml.columnNumber()).arg(xml.errorString()));
    QMap<QString, Expansion> completed;
    QSet<QString> active;
    AppError expansionError;
    std::function<bool(const QString &, Expansion *)> expand;
    expand = [&](const QString &key, Expansion *cost) {
        if (active.contains(key)) { expansionError = problem(422, "SCL_TEMPLATE_CYCLE", "SCL 数据模板存在递归环。"); return false; }
        if (completed.contains(key)) { *cost = completed.value(key); return true; }
        if (active.size() >= 32) { expansionError = problem(422, "SCL_MODEL_LIMIT", "SCL 数据模板展开深度不能超过 32。"); return false; }
        if (!templates.contains(key)) { expansionError = problem(422, "SCL_TEMPLATE_MISSING", "SCL 引用的数据模板不存在。"); return false; }
        active.insert(key);
        Expansion total;
        for (const auto &edge : templates.value(key).edges) {
            Expansion child;
            if (!edge.target.isEmpty() && !expand(edge.target, &child)) return false;
            total.height = qMax(total.height, child.height + 1);
            if (total.height > 32) {
                expansionError = problem(422, "SCL_MODEL_LIMIT", "SCL 数据模板展开深度不能超过 32。"); return false;
            }
            const quint64 nodesPerElement = child.nodes + 1;
            const quint64 leavesPerElement = edge.leaf ? 1 : child.leaves;
            // Memoized paths include their inherited prefix once per expanded
            // child. Bounding strings separately prevents large shared graphs
            // with long names from exhausting memory below the leaf limit.
            const quint64 textPerElement = child.textUnits + edge.nameUnits * child.nodes + edge.ownUnits;
            constexpr quint64 textLimit = Limits::MaximumExpandedTextBytes / 2;
            if (nodesPerElement > quint64(Limits::MaximumExpandedNodes) / edge.count
                || leavesPerElement > quint64(Limits::MaximumExpandedLeaves) / edge.count
                || textPerElement > textLimit / edge.count
                || total.nodes > quint64(Limits::MaximumExpandedNodes) - nodesPerElement * edge.count
                || total.leaves > quint64(Limits::MaximumExpandedLeaves) - leavesPerElement * edge.count
                || total.textUnits > textLimit - textPerElement * edge.count) {
                expansionError = problem(422, "SCL_MODEL_LIMIT", "SCL 模板展开超过 100000 节点、10000 叶子或 16 MiB 字符串预算。"); return false;
            }
            total.nodes += nodesPerElement * edge.count; total.leaves += leavesPerElement * edge.count;
            total.textUnits += textPerElement * edge.count;
        }
        active.remove(key); completed.insert(key, total); *cost = total; return true;
    };
    for (auto it = templates.cbegin(); it != templates.cend(); ++it) {
        Expansion ignored;
        if (!expand(it.key(), &ignored)) return AppResult<Guard>::failure(expansionError);
    }
    Expansion total;
    for (const auto &instance : instances) {
        Expansion cost;
        if (!expand(instance, &cost)) return AppResult<Guard>::failure(expansionError);
        if (cost.nodes > quint64(Limits::MaximumExpandedNodes) - total.nodes
            || cost.leaves > quint64(Limits::MaximumExpandedLeaves) - total.leaves
            || cost.textUnits > quint64(Limits::MaximumExpandedTextBytes / 2) - total.textUnits)
            return invalid("SCL_MODEL_LIMIT", "SCL 全部逻辑节点实例超过展开节点、叶子或字符串预算。");
        total.nodes += cost.nodes; total.leaves += cost.leaves;
        total.textUnits += cost.textUnits;
    }
    return AppResult<Guard>::success(std::move(result));
}
AppStatus write(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(bytes) != bytes.size() || !file.flush())
        return AppStatus::failure(problem(503, "RESOURCE_STORAGE_UNAVAILABLE", "无法创建 SCL 私有快照。"));
    return AppStatus::success();
}
AppStatus parse(const QString &path, ScdParser *parser) {
    const auto status = parser->parse(path);
    if (!status) return AppStatus::failure(problem(422, "INVALID_SCL", status.error().message));
    for (const auto &issue : parser->validate())
        if (issue.severity == PowerComm::Data::ScdValidationItem::Error)
            return AppStatus::failure(problem(422, "INVALID_SCL", issue.message));
    if (parser->model().ieds.isEmpty())
        return AppStatus::failure(problem(422, "INVALID_SCL", "SCL 中没有 IED 模型。"));
    return AppStatus::success();
}
QString reference(const QString &ln, const QString &object, const SclDataAttributeInfo &attribute) {
    QString path = attribute.path; path.replace('.', '$');
    return ln + '$' + attribute.fc + '$' + object + '$' + path;
}
QJsonValue companion(const SclDataObjectInfo &object, const SclDataAttributeInfo &value,
                     const QString &type, const QString &ln) {
    const SclDataAttributeInfo *chosen = nullptr;
    int closest = -1;
    bool ambiguous = false;
    for (const auto &attribute : object.attributes) {
        if (attribute.basicType.compare(type, Qt::CaseInsensitive) || attribute.fc != value.fc) continue;
        const QString parent = attribute.path.contains('.') ? attribute.path.section('.', 0, -2) : QString{};
        if (!parent.isEmpty() && !value.path.startsWith(parent + '.')) continue;
        if (parent.size() > closest) { chosen = &attribute; closest = parent.size(); ambiguous = false; }
        else if (parent.size() == closest) ambiguous = true;
    }
    return chosen && !ambiguous ? QJsonValue(reference(ln, object.name, *chosen)) : QJsonValue(QJsonValue::Null);
}
QJsonObject catalog(const ScdParser &parser, const Guard &guarded) {
    QJsonArray ieds, points, reports;
    int pointCount = 0, reportCount = 0, unsupported = 0;
    qsizetype emittedBytes = 0;
    bool truncated = false;
    const auto append = [&](QJsonArray *array, const QJsonObject &item) {
        const auto bytes = QJsonDocument(item).toJson(QJsonDocument::Compact).size();
        if (array->size() >= Limits::MaximumCatalogItems || emittedBytes + bytes > 1024 * 1024) { truncated = true; return; }
        array->append(item); emittedBytes += bytes;
    };
    const auto &model = parser.model();
    static const QSet<QString> integers{"int8", "int16", "int24", "int32", "int64", "int8u", "int16u", "int24u", "int32u"};
    for (const auto &ied : model.ieds) {
        QJsonArray aps;
        for (const auto &ap : ied.accessPoints) aps.append(ap.name);
        append(&ieds, {{"name", ied.name}, {"accessPoints", aps}});
        for (const auto &ap : ied.accessPoints)
            for (const auto &ld : ap.logicalDevices)
                for (const auto &node : ld.logicalNodes) {
                    const QString ln = node.prefix + node.lnClass + node.inst;
                    for (const auto &object : node.dataObjects)
                        for (const auto &attribute : object.attributes) {
                            const QString type = attribute.basicType.toLower();
                            if (type == "struct" || type == "quality" || type == "timestamp") continue;
                            const int valueType = type == "boolean" ? 0 : integers.contains(type) ? 1 : type == "float32" ? 2 : -1;
                            if (valueType < 0 || (attribute.fc != "ST" && attribute.fc != "MX")) { ++unsupported; continue; }
                            ++pointCount;
                            append(&points, {{"ied", ied.name}, {"accessPoint", ap.name},
                                {"domain", ld.name.isEmpty() ? ied.name + ld.inst : ld.name},
                                {"valueReference", reference(ln, object.name, attribute)}, {"fc", attribute.fc},
                                {"kind", valueType == 0 || (valueType == 1 && attribute.fc == "ST") ? 0 : 1}, {"valueType", valueType},
                                {"qualityReference", companion(object, attribute, "Quality", ln)},
                                {"timestampReference", companion(object, attribute, "Timestamp", ln)}});
                        }
                }
    }
    QMap<QString, int> seenReports;
    for (const auto &report : model.reportControls) {
        const QString key = reportKey(report.iedName, report.ldInst, report.logicalNode, report.name);
        const auto locations = guarded.reportLocations.value(key);
        const int index = seenReports[key]++;
        const QString apName = locations.value(index);
        QString domain = report.iedName + report.ldInst;
        for (const auto &ied : model.ieds) if (ied.name == report.iedName)
            for (const auto &ap : ied.accessPoints) if (ap.name == apName)
                for (const auto &ld : ap.logicalDevices) if (ld.inst == report.ldInst && !ld.name.isEmpty()) domain = ld.name;
        ++reportCount;
        append(&reports, {{"ied", report.iedName}, {"accessPoint", apName}, {"domain", domain},
            {"reportControlReference", report.logicalNode + (report.buffered ? "$BR$" : "$RP$") + report.name},
            {"dataset", report.dataSet.isEmpty() ? QString{} : report.logicalNode + '$' + report.dataSet}, {"buffered", report.buffered}});
    }
    return {{"ieds", ieds}, {"points", points}, {"reports", reports},
        {"totals", QJsonObject{{"ieds", model.ieds.size()}, {"points", pointCount}, {"reports", reportCount}, {"unsupported", unsupported}}},
        {"truncated", truncated}};
}
}

PowerComm::App::AppResult<QJsonObject> Iec61850Resources::inspect(const QJsonObject &body) {
    if (!exactKeys(body, {"fileName", "contentBase64"}) || !body.value("fileName").isString()
        || !body.value("contentBase64").isString() || !fileName(body.value("fileName").toString()))
        return rejected<QJsonObject>(400, "INVALID_REQUEST", "须仅提供合法 SCD/ICD/CID/SCL 文件名和 contentBase64。");
    const auto decoded = decode(body.value("contentBase64").toString());
    if (!decoded) return AppResult<QJsonObject>::failure(decoded.error());
    const auto guarded = guard(decoded.value());
    if (!guarded) return AppResult<QJsonObject>::failure(guarded.error());
    QTemporaryDir directory;
    if (!directory.isValid()) return rejected<QJsonObject>(503, "RESOURCE_STORAGE_UNAVAILABLE", "无法创建 SCL 私有目录。");
    const auto written = write(directory.filePath("resource.scd"), decoded.value());
    if (!written) return AppResult<QJsonObject>::failure(written.error());
    ScdParser parser;
    const auto parsed = parse(directory.filePath("resource.scd"), &parser);
    if (!parsed) return AppResult<QJsonObject>::failure(parsed.error());
    const QString sha = QString::fromLatin1(QCryptographicHash::hash(decoded.value(), QCryptographicHash::Sha256).toHex());
    return AppResult<QJsonObject>::success({{"resource", QJsonObject{{"id", sha}, {"fileName", body.value("fileName")},
        {"sha256", sha}, {"contentBase64", body.value("contentBase64")}}}, {"bytes", decoded.value().size()}, {"catalog", catalog(parser, guarded.value())}});
}

PowerComm::App::AppResult<Iec61850Resources::Resolution> Iec61850Resources::resolve(const QJsonObject &project,bool partitioned) {
    Resolution result;
    if (!project.contains("iec61850Resources")) return AppResult<Resolution>::success(std::move(result));
    if (!project.value("iec61850Resources").isArray())
        return rejected<Resolution>(422, "INVALID_RESOURCE_BUNDLE", "iec61850Resources 须为数组。");
    const auto resources = project.value("iec61850Resources").toArray();
    if (resources.size() > (partitioned ? 256 : MaximumResources))
        return rejected<Resolution>(413, "RESOURCE_BUNDLE_TOO_LARGE", "工程最多保存四份 SCL 资源。");
    if (resources.isEmpty()) return AppResult<Resolution>::success(std::move(result));
    struct Source { QString id; QByteArray bytes; };
    QVector<Source> sources;
    QSet<QString> ids;
    qsizetype total = 0;
    static const QRegularExpression identifier("^[a-f0-9]{64}$");
    for (const auto &entry : resources) {
        const auto resource = entry.toObject();
        if (!entry.isObject() || !exactKeys(resource, {"id", "fileName", "sha256", "contentBase64"})
            || !resource.value("id").isString() || !resource.value("fileName").isString()
            || !resource.value("sha256").isString() || !resource.value("contentBase64").isString()
            || !fileName(resource.value("fileName").toString()))
            return rejected<Resolution>(422, "INVALID_RESOURCE_BUNDLE", "SCL 资源字段或文件名无效。");
        const QString id = resource.value("id").toString();
        if (!identifier.match(id).hasMatch() || resource.value("sha256") != id || ids.contains(id))
            return rejected<Resolution>(422, "INVALID_RESOURCE_BUNDLE", "SCL 资源 ID 须为唯一的原件 SHA256 小写十六进制摘要。");
        ids.insert(id);
        const auto decoded = decode(resource.value("contentBase64").toString());
        if (!decoded) return AppResult<Resolution>::failure(decoded.error());
        total += decoded.value().size();
        if (total > (partitioned ? 32*1024*1024 : MaximumBundleBytes))
            return rejected<Resolution>(413, "RESOURCE_BUNDLE_TOO_LARGE", "工程 SCL 资源合计超出该工件预算。");
        if (QCryptographicHash::hash(decoded.value(), QCryptographicHash::Sha256).toHex() != id.toLatin1())
            return rejected<Resolution>(422, "RESOURCE_DIGEST_MISMATCH", "SCL 原件与资源 SHA256 不匹配。");
        const auto guarded = guard(decoded.value());
        if (!guarded) return AppResult<Resolution>::failure(guarded.error());
        sources.append({id, decoded.value()});
    }
    result.directory = std::make_shared<QTemporaryDir>();
    if (!result.directory->isValid())
        return rejected<Resolution>(503, "RESOURCE_STORAGE_UNAVAILABLE", "无法创建 SCL 私有目录。");
    for (const auto &source : sources) {
        const QString path = result.directory->filePath(source.id + ".scd");
        const auto written = write(path, source.bytes);
        if (!written) return AppResult<Resolution>::failure(written.error());
        ScdParser parser;
        const auto parsed = parse(path, &parser);
        if (!parsed) return AppResult<Resolution>::failure(parsed.error());
        result.resources.resources.append({source.id, path, QCryptographicHash::hash(source.bytes, QCryptographicHash::Sha256), source.bytes.size()});
    }
    return AppResult<Resolution>::success(std::move(result));
}

} // namespace PowerComm::ForwardModel
