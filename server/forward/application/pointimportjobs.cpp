#include "pointimportjobs.h"
#include "pointtableimport.h"
#include "xlsxpointtable.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRunnable>
#include <QStringDecoder>
#include <QUuid>
#include <atomic>
#include <cmath>
#include <exception>

namespace PowerCommForwarder {
namespace {
constexpr int MaximumJobs = 4;
constexpr qint64 LifetimeMs = 15 * 60 * 1000;
constexpr qsizetype MaximumCandidateBytes = 8 * 1024 * 1024;
enum class ImportPhase { Archive, Workbook, Strings, Worksheet, Rows, Complete };
QString phaseName(int phase) {
    switch (ImportPhase(phase)) {
    case ImportPhase::Archive: return "archive";
    case ImportPhase::Workbook: return "workbook";
    case ImportPhase::Strings: return "strings";
    case ImportPhase::Worksheet: return "worksheet";
    case ImportPhase::Rows: return "rows";
    case ImportPhase::Complete: return "complete";
    }
    return "rows";
}
QString timestamp() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
PointImportReply rejected(int status, const QString &code, const QString &message) {
    return {status, {}, code, message};
}
bool active(const QString &state) {
    return state == "queued" || state == "parsing" || state == "validating" || state == "cancelling";
}
PointImportReply sourceFile(const QJsonObject &body, QByteArray *bytes, QJsonObject *source, bool creating = false) {
    const QStringList fileKeys{"format", "fileName", "contentBase64", "sheetName", "headerRow"};
    const QStringList jobKeys{"expectedRevision", "mapping", "inputChannelId", "outputChannelId"};
    for (auto it = body.begin(); it != body.end(); ++it)
        if (!fileKeys.contains(it.key()) && !(creating && jobKeys.contains(it.key())))
            return rejected(400, "INVALID_REQUEST", "未知导入请求字段：" + it.key());
    const auto format = body.value("format");
    const auto fileName = body.value("fileName");
    const auto content = body.value("contentBase64");
    if (!format.isString() || (format != "csv" && format != "tsv" && format != "xlsx")
        || !fileName.isString() || fileName.toString().trimmed().isEmpty() || fileName.toString().size() > 255
        || fileName.toString().contains(QChar('\0')) || !content.isString())
        return rejected(400, "INVALID_REQUEST", "须提供 csv/tsv/xlsx 格式、非空文件名（最多 255 字符）和 contentBase64。");
    const bool xlsx = format == "xlsx";
    if (!xlsx && (body.contains("sheetName") || body.contains("headerRow")))
        return rejected(400, "INVALID_REQUEST", "CSV/TSV 不接受工作表或表头行选择。");
    if (xlsx) {
        if ((creating || body.contains("sheetName")) && (!body.value("sheetName").isString()
            || body.value("sheetName").toString().trimmed().isEmpty() || body.value("sheetName").toString().size() > 128))
            return rejected(400, "INVALID_REQUEST", "XLSX 工作表名称须为非空文本且不超过 128 字符；创建任务须显式提供。");
        if (creating || body.contains("headerRow")) {
            const QJsonValue value = body.value("headerRow");
            const double row = value.toDouble(-1);
            if (!value.isDouble() || row < 1 || row > 1000 || row != std::floor(row))
                return rejected(400, "INVALID_REQUEST", "XLSX 表头行须为 1～1000 的整数；创建任务须显式提供。");
        }
    }
    const QString encoded = content.toString();
    if (encoded.size() > ((PointTableImport::MaximumBytes + 2) / 3) * 4)
        return rejected(413, "PAYLOAD_TOO_LARGE", "导入原始文件不得超过 2 MiB。");
    if (encoded.isEmpty() || encoded.size() % 4 != 0)
        return rejected(400, "INVALID_BASE64", "contentBase64 必须是带标准填充的 Base64。");
    int padding = 0;
    for (qsizetype index = 0; index < encoded.size(); ++index) {
        const ushort character = encoded.at(index).unicode();
        if (character == '=') {
            if (++padding > 2 || index < encoded.size() - 2)
                return rejected(400, "INVALID_BASE64", "contentBase64 包含非法填充。");
        } else if (padding || !((character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
                               || (character >= '0' && character <= '9') || character == '+' || character == '/')) {
            return rejected(400, "INVALID_BASE64", "contentBase64 含有非标准 Base64 字符。");
        }
    }
    const QByteArray input = encoded.toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(input, QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.toBase64() != input)
        return rejected(400, "INVALID_BASE64", "contentBase64 不是规范的 Base64 编码。");
    if (decoded.decoded.size() > PointTableImport::MaximumBytes)
        return rejected(413, "PAYLOAD_TOO_LARGE", "导入原始文件不得超过 2 MiB。");
    if (!xlsx) {
        QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
        const QString checked = utf8(decoded.decoded);
        Q_UNUSED(checked);
        if (utf8.hasError()) return rejected(422, "INVALID_UTF8", "CSV/TSV 点表文件必须使用有效 UTF-8 编码。");
    }
    *bytes = decoded.decoded;
    *source = {{"fileName", fileName}, {"format", format}, {"bytes", bytes->size()},
               {"sha256", QString::fromLatin1(QCryptographicHash::hash(*bytes, QCryptographicHash::Sha256).toHex())}};
    if (xlsx && body.contains("sheetName")) {
        source->insert("sheetName", body.value("sheetName"));
        source->insert("headerRow", body.value("headerRow").toInt(1));
    }
    return {};
}
QJsonObject issue(const QString &code, const QString &message) {
    return {{"row", QJsonValue(QJsonValue::Null)}, {"column", QJsonValue(QJsonValue::Null)}, {"code", code}, {"message", message}};
}
}

struct PointImportJobs::Task {
    std::atomic<bool> cancel{false};
    std::atomic<bool> started{false};
    std::atomic<bool> done{false};
    std::atomic<qint64> bytesRead{0};
    std::atomic<int> rowsRead{0};
    std::atomic<int> phase{int(ImportPhase::Rows)};
    PointTableImport::Result result;
    QByteArray candidate;
};

struct PointImportJobs::Job {
    QString id;
    QString state = "queued";
    QString createdAt;
    QString updatedAt;
    QString expiresAt;
    qint64 deadline = 0;
    qint64 created = 0;
    QString baseRevision;
    QString committedRevision;
    QJsonObject source;
    QJsonObject mapping;
    QString inputChannelId;
    QString outputChannelId;
    QString preflight = "pending";
    QJsonObject error;
    PointTableImport::Result result;
    QByteArray candidate;
    std::shared_ptr<Task> task;
};

PointImportJobs::PointImportJobs(Preflight preflight, QObject *parent)
    : QObject(parent), m_preflight(std::move(preflight)), m_pool(this), m_poll(this) {
    m_clock.start();
    m_pool.setMaxThreadCount(1);
    m_pool.setExpiryTimeout(30000);
    m_poll.setInterval(100);
    connect(&m_poll, &QTimer::timeout, this, [this] { collect(); });
    m_poll.start();
}

PointImportJobs::~PointImportJobs() { shutdown(); }

void PointImportJobs::shutdown() {
    if (m_stopping) return;
    m_stopping = true;
    m_poll.stop();
    for (const auto &job : m_jobs) job->task->cancel.store(true, std::memory_order_relaxed);
    m_pool.clear();
    m_pool.waitForDone();
    m_jobs.clear();
}

PointImportReply PointImportJobs::inspect(const QJsonObject &body) const {
    QByteArray bytes;
    QJsonObject source;
    const auto file = sourceFile(body, &bytes, &source);
    if (!file.code.isEmpty()) return file;
    if (source.value("format") == "xlsx") {
        const auto inspected = XlsxPointTable::inspect(bytes, body.value("sheetName").toString(), body.value("headerRow").toInt(1));
        if (!inspected.valid) return rejected(422, inspected.code, inspected.message);
        if (!inspected.selectedSheet.isEmpty()) {
            source.insert("sheetName", inspected.selectedSheet); source.insert("headerRow", inspected.headerRow);
        }
        return {200, {{"headers", inspected.headers}, {"sampleRows", inspected.sampleRows}, {"source", source},
                      {"sheets", inspected.sheets}, {"selectedSheet", inspected.selectedSheet.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(inspected.selectedSheet)},
                      {"headerRow", inspected.headerRow}}, {}, {}};
    }
    const auto inspected = PointTableImport::inspect(bytes, source.value("format") == "tsv" ? QChar('\t') : QChar(','));
    if (!inspected.valid) return rejected(422, inspected.code, inspected.message);
    return {200, {{"headers", inspected.headers}, {"sampleRows", inspected.sampleRows}, {"source", source}}, {}, {}};
}

PointImportReply PointImportJobs::create(const QJsonObject &body, const QString &revision, const QByteArray &baseProject) {
    collect();
    if (m_stopping) return rejected(503, "SHUTTING_DOWN", "服务正在停止。");
    if (!body.value("expectedRevision").isString() || body.value("expectedRevision") != revision)
        return rejected(409, "REVISION_CONFLICT", "草稿版本已变化，请重新读取。");
    if (!body.value("mapping").isObject() || !body.value("inputChannelId").isString()
        || body.value("inputChannelId").toString().trimmed().isEmpty() || !body.value("outputChannelId").isString()
        || body.value("outputChannelId").toString().trimmed().isEmpty())
        return rejected(400, "INVALID_REQUEST", "须提供 mapping 和采集/转发通道稳定 ID。");
    const QJsonObject mapping = body.value("mapping").toObject();
    const QStringList requiredColumns{"id", "name", "type", "inputIoa", "outputIoa"};
    const QStringList optionalColumns{"unit", "description"};
    for (const QString &column : requiredColumns)
        if (!mapping.contains(column)) return rejected(400, "INVALID_REQUEST", "缺少必填列映射：" + column);
    for (auto it = mapping.begin(); it != mapping.end(); ++it) {
        if (!requiredColumns.contains(it.key()) && !optionalColumns.contains(it.key()))
            return rejected(400, "INVALID_REQUEST", "未知列映射字段：" + it.key());
        if (optionalColumns.contains(it.key()) && it.value().isNull()) continue;
        const double index = it.value().toDouble(-1);
        if (!it.value().isDouble() || index < 0 || index >= PointTableImport::MaximumColumns || index != std::floor(index))
            return rejected(400, "INVALID_REQUEST", "列映射须为 0～63 的整数索引：" + it.key());
    }
    if (baseProject.isEmpty()) return rejected(503, "STORAGE_UNAVAILABLE", "当前草稿正文无法读取或摘要无效。");
    QByteArray bytes;
    QJsonObject source;
    const auto file = sourceFile(body, &bytes, &source, true);
    if (!file.code.isEmpty()) return file;
    if (m_jobs.size() >= MaximumJobs) {
        auto oldest = m_jobs.end();
        for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it)
            if (!active(it.value()->state) && (oldest == m_jobs.end() || it.value()->created < oldest.value()->created)) oldest = it;
        if (oldest != m_jobs.end()) m_jobs.erase(oldest);
    }
    if (m_jobs.size() >= MaximumJobs) return rejected(429, "IMPORT_QUOTA_EXCEEDED", "最多同时保留 4 个导入任务，请取消任务或稍后重试。");
    const auto job = std::make_shared<Job>();
    job->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    job->createdAt = job->updatedAt = timestamp();
    job->expiresAt = QDateTime::currentDateTimeUtc().addMSecs(LifetimeMs).toString(Qt::ISODateWithMs);
    job->created = m_clock.elapsed(); job->deadline = job->created + LifetimeMs;
    job->baseRevision = revision; job->source = source; job->mapping = body.value("mapping").toObject();
    job->inputChannelId = body.value("inputChannelId").toString(); job->outputChannelId = body.value("outputChannelId").toString();
    job->task = std::make_shared<Task>();
    const bool xlsx = source.value("format") == "xlsx";
    job->task->phase.store(int(xlsx ? ImportPhase::Archive : ImportPhase::Rows), std::memory_order_relaxed);
    PointTableImport::Request request;
    request.content = std::move(bytes); request.delimiter = source.value("format") == "tsv" ? QChar('\t') : QChar(',');
    request.baseProject = baseProject; request.mapping = job->mapping;
    request.inputChannelId = job->inputChannelId; request.outputChannelId = job->outputChannelId;
    if (xlsx) {request.sheetName = source.value("sheetName").toString(); request.headerRow = source.value("headerRow").toInt();}
    m_jobs.insert(job->id, job);
    m_pool.start(QRunnable::create([task = job->task, request = std::move(request), xlsx] {
        task->started.store(true, std::memory_order_relaxed);
        try {
            PointTableImport::Callbacks callbacks;
            callbacks.cancelled = [task] { return task->cancel.load(std::memory_order_relaxed); };
            callbacks.progress = [task](qint64 bytesRead, int rowsRead) {
                task->bytesRead.store(bytesRead, std::memory_order_relaxed);
                task->rowsRead.store(rowsRead, std::memory_order_relaxed);
            };
            callbacks.phase = [task](const QString &name) {
                for (int phase = int(ImportPhase::Archive); phase <= int(ImportPhase::Complete); ++phase)
                    if (name == phaseName(phase)) {task->phase.store(phase, std::memory_order_relaxed); return;}
            };
            task->result = xlsx ? XlsxPointTable::build(request, callbacks) : PointTableImport::build(request, callbacks);
            if (task->result.valid && !task->cancel.load(std::memory_order_relaxed)) {
                task->phase.store(int(ImportPhase::Complete), std::memory_order_relaxed);
                task->candidate = QJsonDocument(task->result.project).toJson(QJsonDocument::Compact);
                if (task->candidate.size() > MaximumCandidateBytes) {
                    task->result.valid = false; task->result.code = "PAYLOAD_TOO_LARGE";
                    task->result.message = "导入后的完整工程超过 8 MiB。";
                    task->result.errors.append(issue(task->result.code, task->result.message)); ++task->result.errorCount;
                    task->candidate.clear();
                }
            }
            task->result.project = {};
        } catch (const std::exception &) {
            task->result.valid = false; task->result.code = "IMPORT_FAILED"; task->result.message = "导入解析失败。";
            task->result.errors = QJsonArray{issue(task->result.code, task->result.message)}; task->result.errorCount = 1;
            task->candidate.clear();
        }
        task->done.store(true, std::memory_order_release);
    }));
    return {202, describe(*job), {}, {}};
}

void PointImportJobs::collect() {
    if (m_stopping) return;
    for (auto it = m_jobs.begin(); it != m_jobs.end();) {
        const auto job = it.value();
        if (job->deadline <= m_clock.elapsed()) {
            job->task->cancel.store(true, std::memory_order_relaxed);
            it = m_jobs.erase(it); continue;
        }
        ++it;
        if (!active(job->state)) continue;
        const auto task = job->task;
        if (!task->done.load(std::memory_order_acquire)) {
            if (job->state == "queued" && task->started.load(std::memory_order_relaxed)) {
                job->state = "parsing"; job->updatedAt = timestamp();
            }
            continue;
        }
        if (task->cancel.load(std::memory_order_relaxed) || task->result.cancelled) {
            job->state = "cancelled"; job->result = {}; job->candidate.clear();
            task->result = {}; task->candidate.clear(); job->updatedAt = timestamp(); continue;
        }
        job->result = std::move(task->result); job->candidate = std::move(task->candidate);
        for (qsizetype index = 0; index < job->result.errors.size(); ++index) {
            QJsonObject error = job->result.errors.at(index).toObject();
            if (error.value("row").isDouble() && error.value("row").toInt() == 0) {
                error.insert("row", QJsonValue(QJsonValue::Null)); job->result.errors.replace(index, error);
            }
        }
        if (!job->result.valid || job->result.errorCount > 0) {
            job->state = "failed"; job->candidate.clear();
            job->error = {{"code", job->result.code.isEmpty() ? QString("INVALID_POINT_TABLE") : job->result.code},
                          {"message", job->result.message.isEmpty() ? QString("点表包含错误，未生成可提交工程。") : job->result.message}};
        } else {
            job->state = "validating";
            const QString error = m_preflight(job->candidate);
            if (error.isEmpty()) {job->state = "ready"; job->preflight = "passed";}
            else {
                job->state = "failed"; job->preflight = "failed"; job->candidate.clear();
                job->error = {{"code", "INVALID_CONFIG"}, {"message", error}};
                job->result.errors.append(issue("INVALID_CONFIG", error)); ++job->result.errorCount;
            }
        }
        job->updatedAt = timestamp();
    }
}

std::shared_ptr<PointImportJobs::Job> PointImportJobs::find(const QString &id) {
    collect();
    return m_jobs.value(id);
}

QJsonObject PointImportJobs::describe(const Job &job) const {
    return {{"id", job.id}, {"state", job.state}, {"createdAt", job.createdAt}, {"updatedAt", job.updatedAt},
            {"expiresAt", job.expiresAt}, {"baseRevision", job.baseRevision},
            {"committedRevision", job.committedRevision.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(job.committedRevision)},
            {"source", job.source}, {"mapping", job.mapping}, {"inputChannelId", job.inputChannelId}, {"outputChannelId", job.outputChannelId},
            {"progress", QJsonObject{{"bytesRead", job.task->bytesRead.load(std::memory_order_relaxed)},
                {"bytesTotal", job.source.value("bytes")}, {"rowsRead", job.task->rowsRead.load(std::memory_order_relaxed)},
                {"phase", phaseName(job.task->phase.load(std::memory_order_relaxed))}}},
            {"statistics", QJsonObject{{"rowCount", job.result.rowCount}, {"validRows", job.result.validRows}, {"invalidRows", job.result.invalidRows},
                {"errorCount", job.result.errorCount}, {"errorsTruncated", job.result.errorsTruncated}}},
            {"preflight", QJsonObject{{"state", job.preflight}}},
            {"error", job.error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(job.error)}};
}

PointImportReply PointImportJobs::status(const QString &id) {
    const auto job = find(id);
    return job ? PointImportReply{200, describe(*job), {}, {}} : rejected(404, "NOT_FOUND", "导入任务不存在、已过期或服务已重启。");
}

PointImportReply PointImportJobs::page(const QString &id, int offset, int limit, bool errors) {
    const auto job = find(id);
    if (!job) return rejected(404, "NOT_FOUND", "导入任务不存在、已过期或服务已重启。");
    if (offset < 0 || limit < 1 || limit > 100) return rejected(400, "INVALID_QUERY", "分页 offset 必须非负，limit 为 1～100。");
    const auto &rows = errors ? job->result.errors : job->result.previewRows;
    QJsonArray items;
    for (qsizetype index = offset; index < rows.size() && index - offset < limit; ++index) items.append(rows.at(index));
    return {200, {{"items", items}, {"total", rows.size()}, {"offset", offset}, {"limit", limit}}, {}, {}};
}

PointImportReply PointImportJobs::cancel(const QString &id) {
    const auto job = find(id);
    if (!job) return rejected(404, "NOT_FOUND", "导入任务不存在、已过期或服务已重启。");
    if (job->state == "committed") return rejected(409, "IMPORT_ALREADY_COMMITTED", "已提交的导入不能取消；可修改或回滚配置草稿。");
    job->task->cancel.store(true, std::memory_order_relaxed);
    if (active(job->state)) job->state = "cancelling";
    else {job->state = "cancelled"; job->candidate.clear(); job->result.previewRows = {}; job->result.errors = {};}
    job->updatedAt = timestamp();
    return {200, describe(*job), {}, {}};
}

PointImportReply PointImportJobs::candidate(const QString &id, const QString &expected, const QString &current,
                                          QByteArray *bytes, QJsonObject *provenance) {
    const auto job = find(id);
    if (!job) return rejected(404, "NOT_FOUND", "导入任务不存在、已过期或服务已重启。");
    if (job->state != "ready" || job->result.errorCount || job->preflight != "passed")
        return rejected(409, "IMPORT_NOT_READY", "只能提交无错误且完整工程预检通过的 ready 导入任务。");
    if (expected.isEmpty() || expected != job->baseRevision || current != job->baseRevision)
        return rejected(409, "REVISION_CONFLICT", "导入基础草稿已变化，请基于最新草稿重新导入。");
    if (job->candidate.isEmpty() || job->candidate.size() > MaximumCandidateBytes)
        return rejected(413, "PAYLOAD_TOO_LARGE", "候选完整工程无效或超过 8 MiB。");
    *bytes = job->candidate;
    *provenance = {{"jobId", job->id}, {"baseRevision", job->baseRevision}, {"operator", "single-admin-token"},
                   {"source", job->source}, {"mapping", job->mapping}, {"inputChannelId", job->inputChannelId},
                   {"outputChannelId", job->outputChannelId}, {"preflight", QJsonObject{{"state", "passed"}}}, {"rowCount", job->result.rowCount}};
    return {};
}

QJsonObject PointImportJobs::committed(const QString &id, const QString &revision) {
    const auto job = m_jobs.value(id);
    if (!job) return {};
    job->state = "committed"; job->committedRevision = revision; job->candidate.clear(); job->updatedAt = timestamp();
    return describe(*job);
}

} // namespace PowerCommForwarder
