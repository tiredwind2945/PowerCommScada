#include "powercomm/pointtable/PointTableImport.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QStringConverter>
#include <QStringList>

namespace powercomm::pointtable {
bool PointTableImport::parseDecimal(QStringView text, quint32 maximum, quint32 *number)
{
    if (text.isEmpty()) return false;
    for (const auto c : text) if (c < QChar('0') || c > QChar('9')) return false;
    bool ok = false;
    const auto parsed = text.toULongLong(&ok, 10);
    if (!ok || parsed > maximum) return false;
    *number = quint32(parsed);
    return true;
}

PointTableImport::ReadError PointTableImport::readTextRecords(const QByteArray &bytes, int headerRow,
    const std::function<bool(const Record &)> &consume, const Callbacks &callbacks, int maximumRecords)
{
    if (bytes.isEmpty() || bytes.size() > MaximumBytes || headerRow < 1 || headerRow > 1000)
        return {QStringLiteral("FILE_SIZE_INVALID"), QStringLiteral("点表须为非空文件且不超过 2 MiB，表头行须在 1～1000 范围内")};
    qsizetype start = 0, end = bytes.size();
    bool quoted = false;int row=1;
    // The existing CSV reader counts records, not physical lines; a quoted
    // newline before the header must therefore not change the selected row.
    for(qsizetype i=0;i<bytes.size();++i) {
        const char c=bytes[i];
        if(c=='"') {
            if(quoted&&i+1<bytes.size()&&bytes[i+1]=='"'){++i;continue;}
            quoted=!quoted;
        } else if(!quoted&&(c=='\n'||c=='\r')) {
            if(row==headerRow){end=i;break;}
            if(c=='\r'&&i+1<bytes.size()&&bytes[i+1]=='\n')++i;
            ++row;start=i+1;
        }
    }
    if(row<headerRow)return {QStringLiteral("HEADER_MISSING"),QStringLiteral("未找到指定表头行")};
    const auto header = QByteArrayView(bytes).sliced(start, end - start);
    quoted = false; bool comma = false, tab = false;
    for (qsizetype i=0; i<header.size(); ++i) {
        const char c=header[i];
        if (c=='"') {
            if (quoted && i+1<header.size() && header[i+1]=='"') { ++i; continue; }
            quoted=!quoted;
        } else if (!quoted && c==',') comma=true;
        else if (!quoted && c=='\t') tab=true;
    }
    if (quoted || comma==tab)
        return {QStringLiteral("TEXT_DELIMITER_AMBIGUOUS"), QStringLiteral("TXT 表头须使用明确的逗号或制表符分列；请保存为 CSV/TSV 后重试"), headerRow};
    return readRecords(bytes, tab ? QChar('\t') : QChar(','), consume, callbacks, maximumRecords);
}
namespace {
using Import = PointTableImport;
using Problem = Import::ReadError;
using Record = Import::Record;

bool sourceValid(const QByteArray &bytes, QChar delimiter, const Import::Cancel &cancel, Problem *problem)
{
    if (cancel && cancel()) {
        *problem = {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true};
        return false;
    }
    if (delimiter != QChar(',') && delimiter != QChar('\t')) {
        *problem = {QStringLiteral("INVALID_DELIMITER"), QStringLiteral("仅支持 CSV 逗号或 TSV 制表符")};
        return false;
    }
    if (bytes.isEmpty() || bytes.size() > Import::MaximumBytes) {
        *problem = {QStringLiteral("FILE_SIZE_INVALID"), QStringLiteral("点表须为非空文件且不超过 2 MiB")};
        return false;
    }
    QStringDecoder decoder(QStringConverter::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = decoder(bytes);
    if (decoder.hasError()) {
        *problem = {QStringLiteral("INVALID_UTF8"), QStringLiteral("文件必须是有效 UTF-8，不能包含损坏或不完整编码")};
        return false;
    }
    if (decoded.isEmpty()) {
        *problem = {QStringLiteral("CSV_EMPTY"), QStringLiteral("点表缺少表头")};
        return false;
    }
    return true;
}

// UTF-8 is verified before scanning. ASCII separators cannot split a multibyte code point.
Problem scan(const QByteArray &bytes, QChar delimiter, const Import::Callbacks &callbacks,
             const std::function<bool(const Record &)> &consume)
{
    enum class State { Start, Unquoted, Quoted, Closed };
    State state = State::Start;
    QByteArray field;
    int fieldUnits = 0;
    QStringList cells;
    int row = 1;
    qsizetype nextCheck = 0;
    const char separator = delimiter.toLatin1();
    const qsizetype start = bytes.startsWith(QByteArray::fromHex("efbbbf")) ? 3 : 0;
    auto cancelled = [&] {return callbacks.cancelled && callbacks.cancelled();};
    auto problem = [&](const QString &code, const QString &message) {
        return Problem{code, message, row, int(cells.size())};
    };
    auto append = [&](char c) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80 || byte >= 0xc0) fieldUnits += byte >= 0xf0 ? 2 : 1;
        field.append(c);
        return fieldUnits <= Import::MaximumFieldUnits;
    };
    auto closeField = [&] {
        if (cells.size() >= Import::MaximumColumns) return false;
        cells.append(QString::fromUtf8(field));
        field.clear(); fieldUnits = 0; state = State::Start;
        return true;
    };
    auto emitRecord = [&](qint64 bytesRead) {
        if (cancelled()) return -1;
        const bool keepScanning = consume({row, cells});
        if (callbacks.progress) callbacks.progress(bytesRead, row - 1);
        ++row; cells.clear();
        return keepScanning ? 1 : 0;
    };
    for (qsizetype index = start; index < bytes.size(); ++index) {
        if (index >= nextCheck) {
            if (cancelled()) return {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true};
            if (callbacks.progress) callbacks.progress(index, row - 2 < 0 ? 0 : row - 2);
            nextCheck = index + 4096;
        }
        const char c = bytes.at(index);
        if (state == State::Quoted) {
            if (c == '"') {
                if (index + 1 < bytes.size() && bytes.at(index + 1) == '"') {
                    if (!append('"')) return problem(QStringLiteral("FIELD_TOO_LONG"), QStringLiteral("字段超过 2048 个 UTF-16 单元"));
                    ++index;
                } else state = State::Closed;
            } else if (!append(c)) return problem(QStringLiteral("FIELD_TOO_LONG"), QStringLiteral("字段超过 2048 个 UTF-16 单元"));
            continue;
        }
        if (c == separator) {
            if (!closeField()) return problem(QStringLiteral("COLUMN_LIMIT_EXCEEDED"), QStringLiteral("记录超过 64 列"));
        } else if (c == '\r' || c == '\n') {
            if (!closeField()) return problem(QStringLiteral("COLUMN_LIMIT_EXCEEDED"), QStringLiteral("记录超过 64 列"));
            if (c == '\r' && index + 1 < bytes.size() && bytes.at(index + 1) == '\n') ++index;
            const int emitted = emitRecord(index + 1);
            if (emitted < 0) return {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true};
            if (!emitted) return {};
        } else if (c == '"') {
            if (state != State::Start) return problem(QStringLiteral("CSV_QUOTE_INVALID"), QStringLiteral("引号只能出现在字段起始位置"));
            state = State::Quoted;
        } else {
            if (state == State::Closed) return problem(QStringLiteral("CSV_QUOTE_INVALID"), QStringLiteral("结束引号后只能有分隔符或换行"));
            if (!append(c)) return problem(QStringLiteral("FIELD_TOO_LONG"), QStringLiteral("字段超过 2048 个 UTF-16 单元"));
            state = State::Unquoted;
        }
    }
    if (state == State::Quoted) return problem(QStringLiteral("CSV_QUOTE_UNCLOSED"), QStringLiteral("字段引号未闭合"));
    if (!cells.isEmpty() || !field.isEmpty() || state != State::Start) {
        if (!closeField()) return problem(QStringLiteral("COLUMN_LIMIT_EXCEEDED"), QStringLiteral("记录超过 64 列"));
        if (emitRecord(bytes.size()) < 0) return {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true};
    }
    if (cancelled()) return {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true};
    if (callbacks.progress) callbacks.progress(bytes.size(), qMax(0, row - 2));
    return {};
}

void addError(Import::Result *result, int row, int column, const QString &code, const QString &message)
{
    ++result->errorCount;
    if (result->errors.size() < Import::MaximumErrors) result->errors.append(QJsonObject{
        {QStringLiteral("row"), row}, {QStringLiteral("column"), column < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(column)},
        {QStringLiteral("code"), code}, {QStringLiteral("message"), message}});
    result->errorsTruncated = result->errorCount > Import::MaximumErrors;
}

void fail(Import::Result *result, const Problem &problem)
{
    result->valid = false; result->project = {};
    result->code = problem.code; result->message = problem.message; result->cancelled = problem.cancelled;
    if (!problem.cancelled) addError(result, problem.row, problem.column, problem.code, problem.message);
}

bool jsonInteger(const QJsonValue &value, int minimum, int maximum)
{
    return value.isDouble() && value.toDouble() >= minimum && value.toDouble() <= maximum
        && value.toDouble() == double(value.toInt(-1));
}

bool selectedChannel(const QJsonArray &channels, const QString &id, bool server)
{
    int matches = 0;
    QJsonObject channel;
    for (const auto &item : channels) {
        if (item.toObject().value(QStringLiteral("id")).toString() != id) continue;
        ++matches; channel = item.toObject();
    }
    return !id.trimmed().isEmpty() && matches == 1 && channel.value(QStringLiteral("enabled")).toBool(true)
        && channel.value(QStringLiteral("protocol")).toInt(0) == 0
        && channel.value(QStringLiteral("role")).toInt(0) == (server ? 1 : 0)
        && channel.value(QStringLiteral("config")).toObject().value(QStringLiteral("type")).toString()
            == (server ? QStringLiteral("iec104-server") : QStringLiteral("iec104-client"));
}

QJsonObject binding(const QString &id, const QString &pointId, const QString &channelId,
                    int mode, quint32 ioa, int type)
{
    return {{QStringLiteral("id"), id}, {QStringLiteral("pointId"), pointId},
        {QStringLiteral("channelId"), channelId}, {QStringLiteral("mode"), mode},
        {QStringLiteral("enabled"), true}, {QStringLiteral("address"), QJsonObject{
            {QStringLiteral("type"), QStringLiteral("iec104")}, {QStringLiteral("ioa"), int(ioa)}, {QStringLiteral("typeId"), type}}}};
}
}

PointTableImport::Inspection PointTableImport::inspect(const QByteArray &bytes, QChar delimiter, const Cancel &cancelled)
{
    Inspection result;
    Problem problem;
    if (!sourceValid(bytes, delimiter, cancelled, &problem)) {
        result.cancelled = problem.cancelled; result.code = problem.code; result.message = problem.message;
        return result;
    }
    const auto parsed = scan(bytes, delimiter, {{}, cancelled}, [&](const Record &record) {
        if (record.row == 1) {
            for (int index = 0; index < record.cells.size(); ++index)
                result.headers.append(QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("name"), record.cells.at(index)}});
        } else result.sampleRows.append(QJsonObject{{QStringLiteral("row"), record.row}, {QStringLiteral("cells"), QJsonArray::fromStringList(record.cells)}});
        return result.sampleRows.size() < 5;
    });
    if (!parsed.code.isEmpty()) {
        result.cancelled = parsed.cancelled; result.code = parsed.code; result.message = parsed.message;
        return result;
    }
    result.valid = !result.headers.isEmpty();
    if (!result.valid) {result.code = QStringLiteral("CSV_EMPTY"); result.message = QStringLiteral("点表缺少表头");}
    return result;
}

PointTableImport::Result PointTableImport::build(const Request &request, const Callbacks &callbacks)
{
    Result result;
    Problem problem;
    if (!sourceValid(request.content, request.delimiter, callbacks.cancelled, &problem)) {fail(&result, problem); return result;}
    return buildRecords(request, [&](const std::function<bool(const Record &)> &consume) {
        return scan(request.content, request.delimiter, callbacks, consume);
    }, callbacks);
}

PointTableImport::Result PointTableImport::buildRecords(const Request &request, const Reader &reader, const Callbacks &callbacks)
{
    Result result;
    if (callbacks.cancelled && callbacks.cancelled()) {
        fail(&result, {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true}); return result;
    }
    QJsonParseError jsonError;
    const auto document = QJsonDocument::fromJson(request.baseProject, &jsonError);
    if (jsonError.error != QJsonParseError::NoError || !document.isObject()
        || document.object().value(QStringLiteral("schemaVersion")).toDouble(-1) != 6) {
        fail(&result, {QStringLiteral("BASE_PROJECT_INVALID"), QStringLiteral("追加导入需要有效的 schemaVersion 6 工程对象")}); return result;
    }
    auto project = document.object();
    for (const QString &key : {QStringLiteral("points"), QStringLiteral("channels"), QStringLiteral("bindings"),
         QStringLiteral("mappings"), QStringLiteral("mappingGroups"), QStringLiteral("forwardRules")}) {
        if (!project.value(key).isUndefined() && !project.value(key).isArray()) {
            fail(&result, {QStringLiteral("BASE_PROJECT_INVALID"), key + QStringLiteral(" 必须为数组")}); return result;
        }
    }
    const auto channels = project.value(QStringLiteral("channels")).toArray();
    if (!selectedChannel(channels, request.inputChannelId, false)) {
        fail(&result, {QStringLiteral("INPUT_CHANNEL_INVALID"), QStringLiteral("请选择工程中唯一且启用的 IEC104 Client 采集通道")}); return result;
    }
    if (!selectedChannel(channels, request.outputChannelId, true)) {
        fail(&result, {QStringLiteral("OUTPUT_CHANNEL_INVALID"), QStringLiteral("请选择工程中唯一且启用的 IEC104 Server 转发通道")}); return result;
    }
    auto points = project.value(QStringLiteral("points")).toArray();
    auto bindings = project.value(QStringLiteral("bindings")).toArray();
    QSet<QString> pointIds, bindingIds;
    QSet<quint32> inputIoas, outputIoas;
    for (const auto &item : points) pointIds.insert(item.toObject().value(QStringLiteral("id")).toString());
    for (const auto &item : bindings) {
        const auto existing = item.toObject();
        bindingIds.insert(existing.value(QStringLiteral("id")).toString());
        const auto address = existing.value(QStringLiteral("address")).toObject();
        if (address.value(QStringLiteral("type")) != QStringLiteral("iec104")
            || !jsonInteger(address.value(QStringLiteral("ioa")), 0, 16777215)) continue;
        const auto ioa = quint32(address.value(QStringLiteral("ioa")).toInt());
        if (existing.value(QStringLiteral("channelId")) == request.inputChannelId && existing.value(QStringLiteral("mode")).toInt(0) == 0) inputIoas.insert(ioa);
        if (existing.value(QStringLiteral("channelId")) == request.outputChannelId && existing.value(QStringLiteral("mode")).toInt(0) == 1) outputIoas.insert(ioa);
    }
    QSet<QString> seenPoints, seenBindings;
    QSet<quint32> seenInputs, seenOutputs;
    QJsonObject indices;
    int width = 0;
    const QStringList requiredFields{QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("inputIoa"), QStringLiteral("outputIoa")};
    const QStringList optionalFields{QStringLiteral("unit"), QStringLiteral("description")};
    bool header = true;
    int headerCoordinate = 0;
    const auto parsed = reader([&](const Record &record) {
        if (header) {
            header = false;
            headerCoordinate = record.row;
            if (!record.errors.isEmpty()) {
                for (const auto &item : record.errors) {
                    const auto issue = item.toObject();
                    addError(&result, record.row, issue.value("column").toInt(-1), issue.value("code").toString(), issue.value("message").toString());
                }
                result.code = record.errors.first().toObject().value("code").toString();
                result.message = QStringLiteral("表头包含不支持的单元格"); return false;
            }
            width = int(record.cells.size());
            if (!width) {fail(&result, {QStringLiteral("EMPTY_HEADER"), QStringLiteral("所选表头行为空"), record.row}); return false;}
            for (auto it = request.mapping.begin(); it != request.mapping.end(); ++it) {
                if (!requiredFields.contains(it.key()) && !optionalFields.contains(it.key())) {
                    fail(&result, {QStringLiteral("MAPPING_INVALID"), QStringLiteral("列映射包含未知字段：") + it.key()}); return false;
                }
            }
            for (const auto &key : requiredFields) {
                if (!jsonInteger(request.mapping.value(key), 0, width - 1)) {
                    fail(&result, {QStringLiteral("MAPPING_INVALID"), QStringLiteral("必填列映射无效：") + key}); return false;
                }
                indices.insert(key, request.mapping.value(key));
            }
            for (const auto &key : optionalFields) {
                const auto value = request.mapping.value(key);
                if (value.isUndefined() || value.isNull()) continue;
                if (!jsonInteger(value, 0, width - 1)) {
                    fail(&result, {QStringLiteral("MAPPING_INVALID"), QStringLiteral("可选列映射无效：") + key}); return false;
                }
                indices.insert(key, value);
            }
            return true;
        }
        ++result.rowCount;
        if (result.rowCount > MaximumRows) {
            ++result.invalidRows;
            fail(&result, {QStringLiteral("ROW_LIMIT_EXCEEDED"), QStringLiteral("点表超过 10000 条数据记录"), record.row}); return false;
        }
        const int before = result.errorCount;
        for (const auto &item : record.errors) {
            const auto issue = item.toObject();
            addError(&result, record.row, issue.value("column").toInt(-1), issue.value("code").toString(), issue.value("message").toString());
        }
        const auto error = [&](const QString &field, const QString &code, const QString &message) {
            addError(&result, record.row, field.isEmpty() ? -1 : indices.value(field).toInt(-1), code, message);
        };
        const auto value = [&](const QString &field) {return indices.contains(field) ? record.cells.value(indices.value(field).toInt()) : QString{};};
        const QString id = value(QStringLiteral("id"));
        const QString name = value(QStringLiteral("name"));
        quint32 type = 0, inputIoa = 0, outputIoa = 0;
        const bool typeValid = parseDecimal(value(QStringLiteral("type")).trimmed(), 255, &type) && (type == 1 || type == 13);
        const bool inputValid = parseDecimal(value(QStringLiteral("inputIoa")).trimmed(), 16777215, &inputIoa);
        const bool outputValid = parseDecimal(value(QStringLiteral("outputIoa")).trimmed(), 16777215, &outputIoa);
        if (record.cells.size() != width) {
            error({}, QStringLiteral("ROW_COLUMN_COUNT"), QStringLiteral("数据记录列数与表头不一致"));
        } else {
            if (id.trimmed().isEmpty()) error(QStringLiteral("id"), QStringLiteral("POINT_ID_REQUIRED"), QStringLiteral("PointId 不能为空"));
            else {
                if (pointIds.contains(id) || seenPoints.contains(id)) error(QStringLiteral("id"), QStringLiteral("POINT_ID_CONFLICT"), QStringLiteral("PointId 与既有工程或本文件其他记录重复"));
                seenPoints.insert(id);
                for (const auto &generated : {QStringLiteral("in-") + id, QStringLiteral("out-") + id}) {
                    if (bindingIds.contains(generated) || seenBindings.contains(generated)) error(QStringLiteral("id"), QStringLiteral("BINDING_ID_CONFLICT"), QStringLiteral("生成绑定 ID 已存在：") + generated);
                    seenBindings.insert(generated);
                }
            }
            if (name.trimmed().isEmpty()) error(QStringLiteral("name"), QStringLiteral("POINT_NAME_REQUIRED"), QStringLiteral("点位名称不能为空"));
            if (!typeValid) error(QStringLiteral("type"), QStringLiteral("TYPE_UNSUPPORTED"), QStringLiteral("类型标识仅支持 TI=1 或 TI=13"));
            if (!inputValid) error(QStringLiteral("inputIoa"), QStringLiteral("INPUT_IOA_INVALID"), QStringLiteral("输入 IOA 须为 0～16777215 的十进制整数"));
            else {
                if (inputIoas.contains(inputIoa) || seenInputs.contains(inputIoa)) error(QStringLiteral("inputIoa"), QStringLiteral("INPUT_IOA_CONFLICT"), QStringLiteral("选中输入通道的 IOA 与既有绑定或本文件重复，包括禁用绑定"));
                seenInputs.insert(inputIoa);
            }
            if (!outputValid) error(QStringLiteral("outputIoa"), QStringLiteral("OUTPUT_IOA_INVALID"), QStringLiteral("输出 IOA 须为 0～16777215 的十进制整数"));
            else {
                if (outputIoas.contains(outputIoa) || seenOutputs.contains(outputIoa)) error(QStringLiteral("outputIoa"), QStringLiteral("OUTPUT_IOA_CONFLICT"), QStringLiteral("选中输出通道的 IOA 与既有绑定或本文件重复，包括禁用绑定"));
                seenOutputs.insert(outputIoa);
            }
        }
        const bool valid = before == result.errorCount;
        result.previewRows.append(QJsonObject{{QStringLiteral("row"), record.row}, {QStringLiteral("id"), id}, {QStringLiteral("name"), name},
            {QStringLiteral("type"), typeValid ? QJsonValue(int(type)) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("inputIoa"), inputValid ? QJsonValue(int(inputIoa)) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("outputIoa"), outputValid ? QJsonValue(int(outputIoa)) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("unit"), value(QStringLiteral("unit"))}, {QStringLiteral("description"), value(QStringLiteral("description"))}, {QStringLiteral("valid"), valid}});
        if (!valid) {++result.invalidRows; return true;}
        ++result.validRows;
        points.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}, {QStringLiteral("kind"), type == 1 ? 0 : 1},
            {QStringLiteral("valueType"), type == 1 ? 0 : 2}, {QStringLiteral("unit"), value(QStringLiteral("unit"))}, {QStringLiteral("description"), value(QStringLiteral("description"))}});
        bindings.append(binding(QStringLiteral("in-") + id, id, request.inputChannelId, 0, inputIoa, int(type)));
        bindings.append(binding(QStringLiteral("out-") + id, id, request.outputChannelId, 1, outputIoa, int(type)));
        return true;
    });
    if (!parsed.code.isEmpty()) {
        if (!parsed.cancelled && !header && parsed.row > headerCoordinate) {++result.rowCount; ++result.invalidRows;}
        fail(&result, parsed); return result;
    }
    if (!result.code.isEmpty()) return result;
    if (!result.rowCount) {fail(&result, {QStringLiteral("NO_DATA_ROWS"), QStringLiteral("点表至少需要一条数据记录")}); return result;}
    if (result.errorCount) {
        result.code = QStringLiteral("IMPORT_ROWS_INVALID"); result.message = QStringLiteral("点表有无效记录，未生成可提交工程"); return result;
    }
    if (callbacks.cancelled && callbacks.cancelled()) {
        fail(&result, {QStringLiteral("IMPORT_CANCELLED"), QStringLiteral("导入已取消"), 0, -1, true}); return result;
    }
    project.insert(QStringLiteral("points"), points); project.insert(QStringLiteral("bindings"), bindings);
    result.valid = true; result.project = project;
    return result;
}

PointTableImport::ReadError PointTableImport::readRecords(const QByteArray &bytes,
    QChar delimiter, const std::function<bool(const Record &)> &consume,
    const Callbacks &callbacks, int maximumRecords)
{
    ReadError error;
    if (maximumRecords < 1 || maximumRecords > 11000) return {QStringLiteral("FILE_ROW_LIMIT"), QStringLiteral("点表扫描预算无效")};
    if (!sourceValid(bytes, delimiter, callbacks.cancelled, &error)) return error;
    bool exceeded = false;
    error = scan(bytes, delimiter, callbacks, [&](const Record &record) {
        if (record.row > maximumRecords) { exceeded = true; return false; }
        return consume(record);
    });
    if (exceeded) return {QStringLiteral("ROW_LIMIT_EXCEEDED"),
        maximumRecords == MaximumRows + 1 ? QStringLiteral("点表超过 10000 行") : QStringLiteral("点表超过 11000 记录扫描预算"), maximumRecords + 1, -1, false};
    return error;
}

std::optional<PointTableSequence::Issue> PointTableSequence::readHeader(const QStringList &headers) {
    columns_.clear();
    for (int index = 0; index < headers.size(); ++index) {
        const auto name = QString(headers[index]).remove(QRegularExpression(QStringLiteral("\\s+")));
        if (name != QStringLiteral("序号") && name != QStringLiteral("点号")) continue;
        for (const auto &column : columns_)
            if (column.name == name)
                return Issue{"HEADER_AMBIGUOUS",QStringLiteral("%1列不唯一，请核对点表后重新导入").arg(name)};
        columns_.append({index,name,std::nullopt});
    }
    return std::nullopt;
}

int PointTableSequence::ordinalColumn() const {
    for (const auto &column : columns_)
        if (column.name == QStringLiteral("序号")) return column.index;
    return -1;
}

std::optional<PointTableSequence::Issue> PointTableSequence::readRow(
    const QStringList &cells, int row, const QString &label) {
    std::optional<Issue> result;
    for (auto &column : columns_) {
        const bool ordinal = column.name == QStringLiteral("序号");
        quint32 value = 0;
        const auto text = cells.value(column.index).trimmed();
        if (text.size() > 10 || !PointTableImport::parseDecimal(text, ordinal ? 1000000 : 16777215, &value)) {
            if (!result) result = Issue{ordinal ? "AUTO_ORDINAL_INVALID" : "POINT_NUMBER_INVALID",
                QStringLiteral("%1 第 %2 行的%3为空或不是有效非负整数，请补全顺序后重新导入。")
                    .arg(label).arg(row).arg(column.name)};
            continue;
        }
        if (column.previous && value != *column.previous + 1 && !result) {
            const quint32 expected = *column.previous + 1;
            const auto missing = value > expected
                ? QStringLiteral("，缺少 %1").arg(value == expected + 1 ? QString::number(expected)
                    : QStringLiteral("%1～%2").arg(expected).arg(value - 1))
                : QStringLiteral("，下一条应为 %1").arg(expected);
            result = Issue{"POINT_NUMBER_SEQUENCE_GAP",
                QStringLiteral("%1 第 %2 行的%3不连续：上一条为 %4，本条为 %5%6。请补全顺序后重新导入。")
                    .arg(label).arg(row).arg(column.name).arg(*column.previous).arg(value).arg(missing)};
        }
        column.previous = value;
    }
    return result;
}
} // namespace powercomm::pointtable
