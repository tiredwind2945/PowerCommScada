#include "powercomm/pointtable/XlsxPointTable.h"

#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QXmlStreamReader>
#include <QtEndian>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace powercomm::pointtable {
namespace {
using Import = PointTableImport;
using Error = Import::ReadError;
const QString Spreadsheet = QStringLiteral("http://schemas.openxmlformats.org/spreadsheetml/2006/main");
const QString StrictSpreadsheet = QStringLiteral("http://purl.oclc.org/ooxml/spreadsheetml/main");
const QString Relationships = QStringLiteral("http://schemas.openxmlformats.org/package/2006/relationships");
const QString OfficeRelationships = QStringLiteral("http://schemas.openxmlformats.org/officeDocument/2006/relationships/");
const QString StrictOfficeRelationships = QStringLiteral("http://purl.oclc.org/ooxml/officeDocument/relationships/");

struct Failure { Error error; };
[[noreturn]] void reject(const QString &code, const QString &message, int row = 0, int column = -1)
{
    throw Failure{{code, message, row, column, false}};
}
void cancellation(const Import::Cancel &cancel)
{
    if (cancel && cancel()) throw Failure{{"IMPORT_CANCELLED", "导入已取消", 0, -1, true}};
}
void phase(const Import::Callbacks &callbacks, const QString &value)
{
    cancellation(callbacks.cancelled);
    if (callbacks.phase) callbacks.phase(value);
}
bool spreadsheetNamespace(QStringView value) { return value == Spreadsheet || value == StrictSpreadsheet; }
bool relationshipType(const QString &value, const QString &kind)
{
    return value == OfficeRelationships + kind || value == StrictOfficeRelationships + kind;
}
bool positive(const QString &value, int maximum, int *number, bool zero = false)
{
    if (value.isEmpty()) return false;
    for (const auto c : value) if (c < QChar('0') || c > QChar('9')) return false;
    bool ok = false;
    const auto parsed = value.toULongLong(&ok);
    if (!ok || parsed > quint64(maximum) || (!zero && parsed == 0)) return false;
    *number = int(parsed); return true;
}
QString safePath(const QString &value, bool directory = false)
{
    if (value.isEmpty() || value.startsWith('/') || value.contains('\\') || value.contains(QChar('\0'))
        || value.contains(':') || value.contains('?') || value.contains('#') || value.contains('%'))
        reject("XLSX_UNSAFE_PATH", "ZIP 包含不安全的部件路径");
    const QString path = directory && value.endsWith('/') ? value.chopped(1) : value;
    for (const auto &segment : path.split('/'))
        if (segment.isEmpty() || segment == "." || segment == "..") reject("XLSX_UNSAFE_PATH", "ZIP 部件路径不得为空或包含相对跳转");
    return value;
}
QString partTarget(const QString &source, const QString &target)
{
    if (target.isEmpty() || target.contains('\\') || target.contains(QChar('\0')) || target.contains(':')
        || target.contains('?') || target.contains('#') || target.contains('%'))
        reject("XLSX_UNSAFE_PATH", "OOXML 关系包含不安全的目标路径");
    QStringList components;
    if (!target.startsWith('/') && source.contains('/')) components = source.left(source.lastIndexOf('/')).split('/');
    const auto pieces = (target.startsWith('/') ? target.mid(1) : target).split('/');
    for (const auto &piece : pieces) {
        if (piece == "..") {
            if (components.isEmpty()) reject("XLSX_UNSAFE_PATH", "OOXML 关系越过包根目录");
            components.removeLast();
        } else if (piece != ".") {
            if (piece.isEmpty()) reject("XLSX_UNSAFE_PATH", "OOXML 关系包含空路径分段");
            components.append(piece);
        }
    }
    return safePath(components.join('/'));
}

class Archive {
public:
    struct Entry {
        QString name;
        QByteArray rawName;
        quint16 flags = 0, method = 0;
        quint32 crc = 0, compressed = 0, expanded = 0, offset = 0;
        qsizetype data = 0, end = 0;
    };
    Archive(const QByteArray &bytes, const Import::Callbacks &callbacks) : m_bytes(bytes), m_callbacks(callbacks) { }
    void open()
    {
        phase(m_callbacks, "archive");
        if (m_bytes.isEmpty() || m_bytes.size() > Import::MaximumBytes) reject("FILE_SIZE_INVALID", "XLSX 原件须为非空文件且不超过 2 MiB");
        if (m_bytes.size() < 22 || u32(0) != 0x04034b50) reject("XLSX_ZIP_INVALID", "文件不是有效的 XLSX ZIP 包");
        qsizetype end = -1;
        for (qsizetype index = m_bytes.size() - 22; index >= qMax(qsizetype(0), m_bytes.size() - 65557); --index)
            if (u32(index) == 0x06054b50 && index + 22 + u16(index + 20) == m_bytes.size()) {end = index; break;}
        if (end < 0) reject("XLSX_ZIP_INVALID", "ZIP 缺少完整中央目录结束记录");
        const auto count = u16(end + 10);
        if (u16(end + 4) || u16(end + 6) || u16(end + 8) != count || count == 0xffff
            || u32(end + 12) == 0xffffffff || u32(end + 16) == 0xffffffff)
            reject("XLSX_ZIP_UNSUPPORTED", "仅支持单卷、非 ZIP64 的 XLSX");
        if (!count || count > XlsxPointTable::MaximumEntries) reject("XLSX_ENTRY_LIMIT", "XLSX ZIP 最多包含 256 个部件");
        const quint64 central = u32(end + 16), centralSize = u32(end + 12);
        if (central + centralSize != quint64(end)) reject("XLSX_ZIP_INVALID", "ZIP 中央目录范围无效");
        qsizetype position = qsizetype(central);
        quint64 expandedTotal = 0;
        for (int index = 0; index < count; ++index) {
            cancellation(m_callbacks.cancelled);
            bounded(position, 46);
            if (u32(position) != 0x02014b50) reject("XLSX_ZIP_INVALID", "ZIP 中央目录条目损坏");
            const quint16 flags = u16(position + 8), method = u16(position + 10);
            if ((flags & ~quint16(0x080e)) || (method != 0 && method != 8) || (method == 0 && (flags & 6))
                || u16(position + 6) >= 45 || u16(position + 34)) reject("XLSX_ZIP_UNSUPPORTED", "ZIP 加密、ZIP64 或压缩方法不受支持");
            const auto nameLength = u16(position + 28), extraLength = u16(position + 30), commentLength = u16(position + 32);
            bounded(position + 46, qint64(nameLength) + extraLength + commentLength);
            if (position + 46 + nameLength + extraLength + commentLength > end) reject("XLSX_ZIP_INVALID", "中央目录条目越界");
            Entry entry;
            entry.rawName = m_bytes.mid(position + 46, nameLength);
            if (entry.rawName.isEmpty()) reject("XLSX_UNSAFE_PATH", "ZIP 部件名称为空");
            for (const char c : entry.rawName) if (static_cast<unsigned char>(c) >= 128) reject("XLSX_UNSAFE_PATH", "XLSX 部件路径仅支持 ASCII");
            entry.name = safePath(QString::fromLatin1(entry.rawName), entry.rawName.endsWith('/'));
            if (m_names.contains(entry.name)) reject("XLSX_DUPLICATE_PART", "ZIP 存在重复部件：" + entry.name);
            m_names.insert(entry.name);
            const QString lower = entry.name.toLower();
            if (lower.endsWith("vbaproject.bin") || lower.contains("/macrosheets/")) reject("XLSX_MACROS_UNSUPPORTED", "不支持含宏的 Excel 文件");
            const auto attributes = u32(position + 38);
            if ((u16(position + 4) >> 8) == 3 && ((attributes >> 16) & 0170000) == 0120000) reject("XLSX_UNSAFE_PATH", "ZIP 不得包含符号链接");
            checkExtra(position + 46 + nameLength, extraLength);
            entry.flags = flags; entry.method = method; entry.crc = u32(position + 16);
            entry.compressed = u32(position + 20); entry.expanded = u32(position + 24); entry.offset = u32(position + 42);
            if (entry.compressed == 0xffffffff || entry.expanded == 0xffffffff || entry.offset == 0xffffffff) reject("XLSX_ZIP_UNSUPPORTED", "不支持 ZIP64 大文件字段");
            expandedTotal += entry.expanded;
            if (entry.expanded > XlsxPointTable::MaximumPartBytes || expandedTotal > XlsxPointTable::MaximumExpandedBytes)
                reject("XLSX_EXPANSION_LIMIT", "XLSX 单部件解压不得超过 16 MiB，合计不得超过 32 MiB");
            local(&entry, qsizetype(central));
            m_entries.append(entry);
            position += 46 + nameLength + extraLength + commentLength;
        }
        if (quint64(position) != central + centralSize) reject("XLSX_ZIP_INVALID", "ZIP 中央目录大小与条目不一致");
        std::sort(m_entries.begin(), m_entries.end(), [](const Entry &a, const Entry &b) { return a.offset < b.offset; });
        qsizetype previous = 0;
        quint64 actualTotal = 0;
        for (const auto &entry : m_entries) {
            if (entry.offset < previous) reject("XLSX_ZIP_INVALID", "ZIP 部件范围重叠");
            previous = entry.end;
            auto content = extract(entry);
            actualTotal += quint64(content.size());
            if (actualTotal > XlsxPointTable::MaximumExpandedBytes) reject("XLSX_EXPANSION_LIMIT", "XLSX 实际解压合计超过 32 MiB");
            m_parts.insert(entry.name, std::move(content));
        }
        if (m_callbacks.progress) m_callbacks.progress(m_bytes.size(), 0);
    }
    QByteArray part(const QString &name) const
    {
        if (!m_parts.contains(name) || name.endsWith('/')) reject("XLSX_PART_MISSING", "XLSX 缺少部件：" + name);
        return m_parts.value(name);
    }
    qsizetype sourceSize() const { return m_bytes.size(); }
    QStringList names() const { return m_parts.keys(); }
private:
    void bounded(qint64 offset, qint64 size) const
    {
        if (offset < 0 || size < 0 || quint64(offset) + quint64(size) > quint64(m_bytes.size())) reject("XLSX_ZIP_INVALID", "ZIP 字段或部件越界");
    }
    quint16 u16(qsizetype position) const { bounded(position, 2); return qFromLittleEndian<quint16>(m_bytes.constData() + position); }
    quint32 u32(qsizetype position) const { bounded(position, 4); return qFromLittleEndian<quint32>(m_bytes.constData() + position); }
    void checkExtra(qsizetype offset, int length) const
    {
        const auto end = offset + length;
        while (offset < end) {
            if (end - offset < 4) reject("XLSX_ZIP_INVALID", "ZIP extra 字段不完整");
            const auto tag = u16(offset), size = u16(offset + 2);
            if (tag == 1) reject("XLSX_ZIP_UNSUPPORTED", "不支持 ZIP64 extra 字段");
            offset += 4;
            if (size > end - offset) reject("XLSX_ZIP_INVALID", "ZIP extra 字段越界");
            offset += size;
        }
    }
    void local(Entry *entry, qsizetype central) const
    {
        const auto offset = qsizetype(entry->offset);
        bounded(offset, 30);
        if (u32(offset) != 0x04034b50 || u16(offset + 4) >= 45 || u16(offset + 6) != entry->flags || u16(offset + 8) != entry->method)
            reject("XLSX_ZIP_INVALID", "ZIP 本地头与中央目录不一致");
        const auto nameLength = u16(offset + 26), extraLength = u16(offset + 28);
        bounded(offset + 30, qint64(nameLength) + extraLength);
        if (m_bytes.mid(offset + 30, nameLength) != entry->rawName) reject("XLSX_ZIP_INVALID", "ZIP 本地部件名称不一致");
        checkExtra(offset + 30 + nameLength, extraLength);
        const bool descriptor = entry->flags & 8;
        for (const auto &pair : {qMakePair(u32(offset + 14), entry->crc), qMakePair(u32(offset + 18), entry->compressed), qMakePair(u32(offset + 22), entry->expanded)})
            if (pair.first != pair.second && (!descriptor || pair.first != 0)) reject("XLSX_ZIP_INVALID", "ZIP 本地大小或 CRC 与中央目录不一致");
        entry->data = offset + 30 + nameLength + extraLength;
        bounded(entry->data, entry->compressed);
        entry->end = entry->data + entry->compressed;
        if (descriptor) {
            qsizetype cursor = entry->end;
            bounded(cursor, 12);
            const bool plain = u32(cursor) == entry->crc && u32(cursor + 4) == entry->compressed && u32(cursor + 8) == entry->expanded;
            if (!plain) {
                if (u32(cursor) != 0x08074b50) reject("XLSX_ZIP_INVALID", "ZIP data descriptor 与中央目录不一致");
                cursor += 4; bounded(cursor, 12);
                if (u32(cursor) != entry->crc || u32(cursor + 4) != entry->compressed || u32(cursor + 8) != entry->expanded)
                    reject("XLSX_ZIP_INVALID", "ZIP data descriptor 与中央目录不一致");
            }
            entry->end = cursor + 12;
        }
        if (entry->end > central) reject("XLSX_ZIP_INVALID", "ZIP 部件侵入中央目录");
    }
    QByteArray extract(const Entry &entry) const
    {
        QByteArray output;
        output.reserve(int(entry.expanded));
        quint32 checksum = quint32(crc32(0, Z_NULL, 0));
        if (entry.method == 0) {
            if (entry.compressed != entry.expanded) reject("XLSX_ZIP_INVALID", "未压缩 ZIP 部件大小不一致");
            for (qsizetype offset = 0; offset < entry.compressed; offset += 4096) {
                cancellation(m_callbacks.cancelled);
                const int length = int(qMin(qsizetype(4096), qsizetype(entry.compressed) - offset));
                const auto data = m_bytes.constData() + entry.data + offset;
                output.append(data, length); checksum = quint32(crc32(checksum, reinterpret_cast<const Bytef *>(data), length));
                if (m_callbacks.progress) m_callbacks.progress(entry.data + offset + length, 0);
            }
        } else {
            z_stream stream{};
            if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) reject("XLSX_INFLATE_FAILED", "无法初始化 XLSX 解压");
            struct End { z_stream *stream; ~End() { inflateEnd(stream); } } end{&stream};
            stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(m_bytes.constData() + entry.data));
            stream.avail_in = entry.compressed;
            int status = Z_OK;
            do {
                cancellation(m_callbacks.cancelled);
                char buffer[4096];
                stream.next_out = reinterpret_cast<Bytef *>(buffer); stream.avail_out = sizeof(buffer);
                status = inflate(&stream, Z_NO_FLUSH);
                const int length = int(sizeof(buffer) - stream.avail_out);
                if (quint64(output.size()) + quint64(length) > entry.expanded || output.size() + length > XlsxPointTable::MaximumPartBytes)
                    reject("XLSX_EXPANSION_LIMIT", "XLSX 实际解压超过声明大小或单部件上限");
                output.append(buffer, length); checksum = quint32(crc32(checksum, reinterpret_cast<const Bytef *>(buffer), length));
                if (m_callbacks.progress) m_callbacks.progress(entry.data + stream.total_in, 0);
                if (status != Z_OK && status != Z_STREAM_END) reject("XLSX_INFLATE_FAILED", "XLSX DEFLATE 数据损坏或不完整");
            } while (status != Z_STREAM_END);
            if (stream.total_in != entry.compressed) reject("XLSX_ZIP_INVALID", "DEFLATE 尾部包含未消费数据");
        }
        if (output.size() != entry.expanded || checksum != entry.crc) reject("XLSX_CRC_INVALID", "XLSX 部件大小或 CRC 校验失败：" + entry.name);
        return output;
    }
    const QByteArray &m_bytes;
    const Import::Callbacks &m_callbacks;
    QList<Entry> m_entries;
    QSet<QString> m_names;
    QHash<QString, QByteArray> m_parts;
};

class Xml {
public:
    Xml(const QByteArray &bytes, const Import::Cancel &cancel) : reader(bytes), m_cancel(cancel)
    {
        reader.setEntityExpansionLimit(0);
    }
    bool next()
    {
        if (reader.atEnd()) {
            if (reader.hasError()) reject("XLSX_XML_INVALID", "OOXML XML 损坏：" + reader.errorString());
            return false;
        }
        if (++m_tokens % 256 == 0) cancellation(m_cancel);
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::DTD || token == QXmlStreamReader::EntityReference)
            reject("XLSX_XML_UNSUPPORTED", "OOXML 不允许 DTD 或自定义实体");
        if (reader.isStartElement()) {
            if (++m_depth > 64) reject("XLSX_XML_LIMIT", "OOXML XML 嵌套超过 64 层");
        } else if (reader.isEndElement()) --m_depth;
        if (reader.hasError()) reject("XLSX_XML_INVALID", "OOXML XML 损坏：" + reader.errorString());
        return true;
    }
    QXmlStreamReader reader;
private:
    Import::Cancel m_cancel;
    int m_tokens = 0, m_depth = 0;
};
struct Relationship { QString type, target; };
QHash<QString, Relationship> relations(const Archive &archive, const QString &path, const QString &source, const Import::Cancel &cancel)
{
    Xml xml(archive.part(path), cancel);
    QHash<QString, Relationship> result;
    bool root = false;
    while (xml.next()) if (xml.reader.isStartElement()) {
        if (!root) {
            if (xml.reader.name() != "Relationships" || xml.reader.namespaceUri() != Relationships) reject("XLSX_XML_INVALID", "OOXML 关系根元素无效");
            root = true;
        } else if (xml.reader.name() == "Relationship" && xml.reader.namespaceUri() == Relationships) {
            const auto attributes = xml.reader.attributes();
            const QString id = attributes.value("Id").toString(), type = attributes.value("Type").toString();
            if (id.isEmpty() || type.isEmpty() || result.contains(id)) reject("XLSX_RELATIONSHIP_INVALID", "OOXML 关系 ID 无效或重复");
            if (type.toLower().contains("vbaproject") || type.toLower().contains("macrosheet")) reject("XLSX_MACROS_UNSUPPORTED", "不支持含宏关系的 Excel 文件");
            if (attributes.value("TargetMode") == "External") reject("XLSX_EXTERNAL_UNSUPPORTED", "XLSX 工作簿不支持外部关系");
            result.insert(id, {type, partTarget(source, attributes.value("Target").toString())});
        }
    }
    if (!root) reject("XLSX_XML_INVALID", "OOXML 关系为空");
    return result;
}
QString relationPath(const QString &part)
{
    const auto slash = part.lastIndexOf('/');
    return (slash < 0 ? QString{} : part.left(slash + 1)) + "_rels/" + part.mid(slash + 1) + ".rels";
}
QHash<QString, QString> contentTypes(const Archive &archive, const Import::Cancel &cancel)
{
    Xml xml(archive.part("[Content_Types].xml"), cancel);
    QHash<QString, QString> result;
    bool root = false;
    while (xml.next()) if (xml.reader.isStartElement()) {
        if (!root) {
            if (xml.reader.name() != "Types" || xml.reader.namespaceUri() != "http://schemas.openxmlformats.org/package/2006/content-types")
                reject("XLSX_XML_INVALID", "OOXML 内容类型根元素无效");
            root = true;
        } else if (xml.reader.name() == "Override" || xml.reader.name() == "Default") {
            const auto attributes = xml.reader.attributes();
            const QString type = attributes.value("ContentType").toString();
            const auto lower = type.toLower();
            if (lower.contains("macroenabled") || lower.contains("vbaproject") || lower.contains("macrosheet")) reject("XLSX_MACROS_UNSUPPORTED", "不支持含宏的 Excel 文件");
            if (xml.reader.name() == "Override") {
                const QString raw = attributes.value("PartName").toString();
                if (!raw.startsWith('/')) reject("XLSX_XML_INVALID", "OOXML 内容类型部件路径无效");
                const QString path = safePath(raw.mid(1));
                if (result.contains(path)) reject("XLSX_DUPLICATE_PART", "OOXML 内容类型部件重复");
                result.insert(path, type);
            }
        }
    }
    if (!root) reject("XLSX_XML_INVALID", "OOXML 内容类型为空");
    return result;
}
struct Sheet { QString name, state, path; };
struct Styles { QSet<int> dates; int count = 0; bool present = false; };
class Workbook {
public:
    Workbook(Archive &archive, const Import::Callbacks &callbacks) : m_archive(archive), m_callbacks(callbacks) { }
    void open()
    {
        phase(m_callbacks, "workbook");
        for (const auto &path : m_archive.names()) if (path.endsWith(".rels")) {
            QString source;
            if (path != "_rels/.rels") {
                const auto marker = path.lastIndexOf("_rels/");
                if (marker < 0 || (marker > 0 && path.at(marker - 1) != QChar('/'))) reject("XLSX_RELATIONSHIP_INVALID", "关系部件路径无效");
                source = path.left(marker) + path.mid(marker + 6).chopped(5);
            }
            relations(m_archive, path, source, m_callbacks.cancelled);
        }
        const auto types = contentTypes(m_archive, m_callbacks.cancelled);
        const auto rootRelations = relations(m_archive, "_rels/.rels", {}, m_callbacks.cancelled);
        QString workbookPath;
        for (const auto &relationship : rootRelations) if (relationshipType(relationship.type, "officeDocument")) {
            if (!workbookPath.isEmpty()) reject("XLSX_RELATIONSHIP_INVALID", "OOXML 工作簿关系重复");
            workbookPath = relationship.target;
        }
        if (workbookPath.isEmpty() || types.value(workbookPath) != "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml")
            reject("XLSX_WORKBOOK_UNSUPPORTED", "仅支持无宏的 XLSX 工作簿");
        const auto relationships = relations(m_archive, relationPath(workbookPath), workbookPath, m_callbacks.cancelled);
        for (const auto &relationship : relationships) if (relationshipType(relationship.type, "sharedStrings")) {
            if (!m_stringsPath.isEmpty()) reject("XLSX_RELATIONSHIP_INVALID", "共享字符串关系重复");
            m_stringsPath = relationship.target;
            if (types.value(m_stringsPath) != "application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml") reject("XLSX_CONTENT_TYPE_INVALID", "共享字符串部件内容类型无效");
        }
        for (const auto &relationship : relationships) if (relationshipType(relationship.type, "styles")) {
            if (!m_stylesPath.isEmpty()) reject("XLSX_RELATIONSHIP_INVALID", "样式关系重复");
            m_stylesPath = relationship.target;
            if (types.value(m_stylesPath) != "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml") reject("XLSX_CONTENT_TYPE_INVALID", "样式部件内容类型无效");
        }
        Xml xml(m_archive.part(workbookPath), m_callbacks.cancelled);
        bool root = false;
        QSet<QString> names, ids;
        QStringList stack;
        while (xml.next()) {
            if (xml.reader.isStartElement()) {
                if (!root) {
                    if (xml.reader.name() != "workbook" || !spreadsheetNamespace(xml.reader.namespaceUri())) reject("XLSX_XML_INVALID", "工作簿根元素无效");
                    root = true;
                }
                const QString parent = stack.isEmpty() ? QString{} : stack.last();
                stack.append(spreadsheetNamespace(xml.reader.namespaceUri()) ? xml.reader.name().toString() : "!" + xml.reader.name().toString());
                if (xml.reader.name() != "sheet" || parent != "sheets" || !spreadsheetNamespace(xml.reader.namespaceUri())) continue;
                const auto attributes = xml.reader.attributes();
                const QString name = attributes.value("name").toString(), id = attributes.value("sheetId").toString();
                QString relation;
                for (const auto &attribute : attributes) if (attribute.name() == "id" && (attribute.namespaceUri() == OfficeRelationships.chopped(1)
                    || attribute.namespaceUri() == StrictOfficeRelationships.chopped(1))) relation = attribute.value().toString();
                int sheetId = 0;
                if (name.isEmpty() || name.size() > 128 || names.contains(name) || !positive(id, 2147483647, &sheetId) || ids.contains(id) || !relationships.contains(relation))
                    reject("XLSX_SHEET_INVALID", "工作表名称、标识或关系无效或重复");
                names.insert(name); ids.insert(id);
                const auto relationship = relationships.value(relation);
                if (!relationshipType(relationship.type, "worksheet")) continue;
                if (types.value(relationship.target) != "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml") reject("XLSX_CONTENT_TYPE_INVALID", "工作表部件内容类型无效");
                QString state = attributes.value("state").toString();
                if (state.isEmpty()) state = "visible";
                if (state != "visible" && state != "hidden" && state != "veryHidden") reject("XLSX_SHEET_INVALID", "工作表显示状态无效");
                if (m_sheets.size() >= XlsxPointTable::MaximumSheets) reject("XLSX_SHEET_LIMIT", "XLSX 最多包含 32 张工作表");
                m_sheets.append({name, state, relationship.target});
            } else if (xml.reader.isEndElement()) stack.removeLast();
        }
        if (!root || m_sheets.isEmpty()) reject("XLSX_SHEET_INVALID", "XLSX 未包含可读取工作表");
    }
    QJsonArray sheets() const
    {
        QJsonArray result;
        for (const auto &sheet : m_sheets) result.append(QJsonObject{{"name", sheet.name}, {"state", sheet.state}});
        return result;
    }
    Sheet select(const QString &name) const
    {
        for (const auto &sheet : m_sheets) if (sheet.name == name) return sheet;
        reject("XLSX_SHEET_NOT_FOUND", "所选工作表不存在：" + name);
    }
    QStringList strings()
    {
        phase(m_callbacks, "strings");
        QStringList result;
        if (m_stringsPath.isEmpty()) return result;
        Xml xml(m_archive.part(m_stringsPath), m_callbacks.cancelled);
        bool root = false, item = false, text = false;
        QString value;
        QStringList stack;
        while (xml.next()) {
            if (xml.reader.isStartElement()) {
                if (!root) {
                    if (xml.reader.name() != "sst" || !spreadsheetNamespace(xml.reader.namespaceUri())) reject("XLSX_XML_INVALID", "共享字符串根元素无效");
                    root = true;
                }
                const QString parent = stack.isEmpty() ? QString{} : stack.last();
                stack.append(spreadsheetNamespace(xml.reader.namespaceUri()) ? xml.reader.name().toString() : "!" + xml.reader.name().toString());
                if (xml.reader.name() == "si" && parent == "sst" && spreadsheetNamespace(xml.reader.namespaceUri())) {
                    if (result.size() >= XlsxPointTable::MaximumSharedStrings) reject("XLSX_STRING_LIMIT", "共享字符串超过 100000 项");
                    item = true; value.clear();
                }
                if (item && xml.reader.name() == "t" && spreadsheetNamespace(xml.reader.namespaceUri()) && !stack.contains("rPh")) text = true;
            } else if (xml.reader.isCharacters() && item && text) value += xml.reader.text();
            else if (xml.reader.isEndElement()) {
                if (xml.reader.name() == "t") text = false;
                if (xml.reader.name() == "si" && item) {result.append(value); item = false;}
                stack.removeLast();
            }
        }
        if (!root) reject("XLSX_XML_INVALID", "共享字符串 XML 为空");
        return result;
    }
    Styles dateStyles()
    {
        Styles result;
        if (m_stylesPath.isEmpty()) return result;
        result.present = true;
        Xml xml(m_archive.part(m_stylesPath), m_callbacks.cancelled);
        QSet<int> dateFormats;
        QStringList stack;
        struct Format { int number = 0, parent = -1; bool own = true; };
        QList<int> baseFormats;
        QList<Format> cellFormats;
        bool root = false;
        while (xml.next()) {
            if (xml.reader.isStartElement()) {
                if (!root) {
                    if (xml.reader.name() != "styleSheet" || !spreadsheetNamespace(xml.reader.namespaceUri())) reject("XLSX_XML_INVALID", "样式根元素无效");
                    root = true;
                }
                const QString parent = stack.isEmpty() ? QString{} : stack.last();
                stack.append(spreadsheetNamespace(xml.reader.namespaceUri()) ? xml.reader.name().toString() : "!" + xml.reader.name().toString());
                if (!spreadsheetNamespace(xml.reader.namespaceUri())) continue;
                if (xml.reader.name() == "numFmt" && parent == "numFmts") {
                    int id = 0;
                    if (!positive(xml.reader.attributes().value("numFmtId").toString(), 2147483647, &id, true)) reject("XLSX_CELL_INVALID", "样式格式编号无效");
                    const QString format = xml.reader.attributes().value("formatCode").toString();
                    QString visible;
                    bool quoted = false;
                    for (int index = 0; index < format.size(); ++index) {
                        const auto c = format.at(index);
                        if (c == QChar('"')) {quoted = !quoted; continue;}
                        if (quoted) continue;
                        if (c == QChar('\\') || c == QChar('_') || c == QChar('*')) {++index; continue;}
                        if (c == QChar('[')) {
                            const auto end = format.indexOf(']', index + 1);
                            if (end < 0) break;
                            const auto content = format.mid(index + 1, end - index - 1).toLower();
                            if (content == "h" || content == "hh" || content == "m" || content == "mm" || content == "s" || content == "ss") visible += content;
                            index = end; continue;
                        }
                        visible += c.toLower();
                    }
                    if (visible.contains('y') || visible.contains('m') || visible.contains('d') || visible.contains('h') || visible.contains('s')) dateFormats.insert(id);
                } else if (xml.reader.name() == "xf" && (parent == "cellXfs" || parent == "cellStyleXfs")) {
                    int id = 0;
                    const QString raw = xml.reader.attributes().value("numFmtId").toString();
                    if (!raw.isEmpty() && !positive(raw, 2147483647, &id, true)) reject("XLSX_CELL_INVALID", "单元格样式格式编号无效");
                    if (parent == "cellStyleXfs") baseFormats.append(id);
                    else {
                        Format format{id, -1, !raw.isEmpty()};
                        const auto attributes = xml.reader.attributes();
                        const QString xf = attributes.value("xfId").toString(), apply = attributes.value("applyNumberFormat").toString();
                        if (!xf.isEmpty() && !positive(xf, 100000, &format.parent, true)) reject("XLSX_STYLE_INVALID", "继承样式索引无效");
                        if (!apply.isEmpty()) {
                            if (apply != "0" && apply != "1" && apply != "true" && apply != "false") reject("XLSX_STYLE_INVALID", "applyNumberFormat 值无效");
                            format.own = apply == "1" || apply == "true";
                        }
                        cellFormats.append(format);
                    }
                    if (cellFormats.size() > 100000 || baseFormats.size() > 100000) reject("XLSX_XML_LIMIT", "单元格样式数量超过有界上限");
                }
            } else if (xml.reader.isEndElement()) stack.removeLast();
        }
        if (!root) reject("XLSX_XML_INVALID", "样式 XML 为空");
        result.count = int(cellFormats.size());
        for (int index = 0; index < cellFormats.size(); ++index) {
            const auto format = cellFormats.at(index);
            if (format.parent >= baseFormats.size()) reject("XLSX_STYLE_INVALID", "继承样式索引超出实际样式集合");
            const int id = !format.own && format.parent >= 0 ? baseFormats.at(format.parent) : format.number;
            if ((id >= 14 && id <= 22) || (id >= 27 && id <= 36) || (id >= 45 && id <= 47) || (id >= 50 && id <= 58) || dateFormats.contains(id)) result.dates.insert(index);
        }
        return result;
    }
private:
    Archive &m_archive;
    const Import::Callbacks &m_callbacks;
    QList<Sheet> m_sheets;
    QString m_stringsPath;
    QString m_stylesPath;
};

bool coordinate(const QString &value, int *column, int *row)
{
    int index = 0, col = 0;
    while (index < value.size() && value.at(index) >= QChar('A') && value.at(index) <= QChar('Z')) {
        col = col * 26 + value.at(index).unicode() - 'A' + 1;
        if (col > 16384) return false;
        ++index;
    }
    if (index == 0 || !positive(value.mid(index), 1048576, row)) return false;
    *column = col - 1; return true;
}
QJsonObject cellIssue(int column, const QString &code, const QString &message)
{
    return {{"column", column}, {"code", code}, {"message", message}};
}
QString integerText(const QString &input)
{
    QString mantissa = input;
    int exponent = 0;
    const auto e = input.indexOf(QRegularExpression("[eE]"));
    if (e >= 0) {
        bool ok = false;
        exponent = input.mid(e + 1).toInt(&ok);
        if (!ok || exponent < -10000 || exponent > 10000) return input;
        mantissa = input.left(e);
    }
    const bool negative = mantissa.startsWith('-');
    if (mantissa.startsWith('-') || mantissa.startsWith('+')) mantissa.remove(0, 1);
    const auto dot = mantissa.indexOf('.');
    const int fractional = dot < 0 ? 0 : int(mantissa.size()) - dot - 1;
    mantissa.remove('.');
    int first = 0;
    while (first < mantissa.size() && mantissa.at(first) == QChar('0')) ++first;
    if (first == mantissa.size()) return "0";
    mantissa = mantissa.mid(first);
    const int scale = exponent - fractional;
    if (scale < 0) {
        const int keep = int(mantissa.size()) + scale;
        if (keep <= 0) return input;
        for (int index = keep; index < mantissa.size(); ++index) if (mantissa.at(index) != QChar('0')) return input;
        mantissa = mantissa.left(keep);
    } else if (scale > 0) {
        if (mantissa.size() + scale > Import::MaximumFieldUnits) return input;
        mantissa += QString(scale, QChar('0'));
    }
    return (negative ? QStringLiteral("-") : QString{}) + mantissa;
}
QString cellValue(const QString &type, const QString &raw, const QString &inlineText, bool formula, bool dateStyle, const QStringList &strings,
                  int column, QJsonArray *errors)
{
    const auto invalid = [&](const QString &code, const QString &message) {errors->append(cellIssue(column, code, message)); return QString{};};
    if (formula) return invalid("XLSX_FORMULA_UNSUPPORTED", "公式单元格不受支持，不能使用缓存结果");
    if (type == "e") return invalid("XLSX_ERROR_CELL", "Excel 错误单元格不能导入");
    if (type == "d") return invalid("XLSX_DATE_UNSUPPORTED", "日期单元格不能导入，请转换为明确的文本或数字");
    if (!type.isEmpty() && type != "n" && type != "inlineStr" && type != "str" && type != "s" && type != "b")
        return invalid("XLSX_CELL_UNSUPPORTED", "不支持的 Excel 单元格类型：" + type);
    if (type == "inlineStr") return inlineText;
    if (type == "str") return raw;
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) return {};
    if (type == "s") {
        int index = 0;
        if (!positive(trimmed, XlsxPointTable::MaximumSharedStrings - 1, &index, true) || index >= strings.size())
            return invalid("XLSX_SHARED_STRING_INVALID", "共享字符串索引无效");
        return strings.at(index);
    }
    if (type == "b") {
        if (trimmed != "0" && trimmed != "1") return invalid("XLSX_CELL_INVALID", "Boolean 单元格须为 0 或 1");
        return trimmed;
    }
    if (type.isEmpty() || type == "n") {
        if (dateStyle) return invalid("XLSX_DATE_UNSUPPORTED", "日期或时间数字格式不能导入，请转换为明确的文本或数字");
        static const QRegularExpression number(QStringLiteral("^[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?$"));
        if (!number.match(trimmed).hasMatch()) return invalid("XLSX_CELL_INVALID", "数字单元格值无效");
        bool ok = false;
        const double value = QLocale::c().toDouble(trimmed, &ok);
        if (!ok || !std::isfinite(value)) return invalid("XLSX_CELL_INVALID", "数字单元格值无效");
        return integerText(trimmed);
    }
    return invalid("XLSX_CELL_UNSUPPORTED", "不支持的 Excel 单元格类型：" + type);
}

Error worksheet(Archive &archive, const Sheet &sheet, int headerRow, const QStringList &strings, const Styles &dateStyles,
                const Import::Callbacks &callbacks, const std::function<bool(const Import::Record &)> &consume,
                bool deviceChannelTemplate = false, bool preserveExtraColumns = false)
{
    phase(callbacks, "worksheet");
    Xml xml(archive.part(sheet.path), callbacks.cancelled);
    QStringList stack;
    bool root = false, inRow = false, inCell = false, text = false, valueText = false, formula = false, dateStyle = false;
    bool headerSent = false, sheetData = false, seenValue = false, seenInline = false, seenFormula = false, formulaAttrsValid = true;
    int row = 0, previousRow = 0, column = -1, previousColumn = -1, width = 0, rowsRead = 0;
    QString cellType, raw, inlineText, formulaText, formulaType, formulaIndex, formulaRange;
    struct SharedConcat { int first; int last; int column; int right; };
    QMap<QString,SharedConcat> sharedConcats;
    QMap<int,int> rowConcats;
    QSet<int> rowTextCells;
    bool deviceTemplate = false;
    Import::Record record;
    const auto sendHeader = [&](Import::Record header) {
        while (!header.cells.isEmpty() && header.cells.last().isEmpty()) header.cells.removeLast();
        if(deviceChannelTemplate && headerRow==1 && (sheet.name==QStringLiteral("遥信")||sheet.name==QStringLiteral("遥测"))) {
            QStringList required{QStringLiteral("序号"),QStringLiteral("装置ID"),QStringLiteral("通道ID"),QStringLiteral("装置名称"),QStringLiteral("通道名称")};
            if(sheet.name==QStringLiteral("遥测"))required.append({QStringLiteral("系数"),QStringLiteral("遥测类型"),QStringLiteral("关联信号名称"),QStringLiteral("调度系数")});
            else required.append({QStringLiteral("遥信类型"),QStringLiteral("关联信号名称")});
            deviceTemplate=header.cells.size()==required.size();
            for(int i=0;i<required.size()&&deviceTemplate;++i)deviceTemplate=header.cells[i].trimmed()==required[i];
        }
        headerSent = true; width = int(header.cells.size());
        return consume(header);
    };
    while (xml.next()) {
        if (xml.reader.isStartElement()) {
            if (!root) {
                if (xml.reader.name() != "worksheet" || !spreadsheetNamespace(xml.reader.namespaceUri())) reject("XLSX_XML_INVALID", "工作表根元素无效");
                root = true;
            }
            const QString parent = stack.isEmpty() ? QString{} : stack.last();
            stack.append(spreadsheetNamespace(xml.reader.namespaceUri()) ? xml.reader.name().toString() : "!" + xml.reader.name().toString());
            if (parent == "v" || parent == "f") reject("XLSX_CELL_INVALID", "单元格值或公式不得嵌套元素", row, column);
            if (!spreadsheetNamespace(xml.reader.namespaceUri())) continue;
            if (xml.reader.name() == "sheetData") {
                if (parent != "worksheet" || sheetData) reject("XLSX_XML_INVALID", "sheetData 位置无效或重复");
                sheetData = true;
            } else if (xml.reader.name() == "row") {
                if (parent != "sheetData") reject("XLSX_ROW_INVALID", "row 必须是本工作表 sheetData 的直接子元素");
                const QString reference = xml.reader.attributes().value("r").toString();
                row = previousRow + 1;
                if ((!reference.isEmpty() && !positive(reference, 1048576, &row)) || row > 1048576 || row <= previousRow || inRow)
                    reject("XLSX_ROW_INVALID", "工作表行号无效、重复或顺序倒退", row);
                if (!headerSent && row > headerRow) {
                    if (!sendHeader({headerRow, {}, {}})) return {};
                }
                previousRow = row; inRow = true; previousColumn = -1; record = {row, {}, {}};rowConcats.clear();rowTextCells.clear();
            } else if (xml.reader.name() == "c") {
                if (parent != "row" || !inRow || inCell) reject("XLSX_CELL_INVALID", "c 必须是 row 的直接子元素且不得嵌套", row, column);
                const QString reference = xml.reader.attributes().value("r").toString();
                int referenceRow = row;
                column = previousColumn + 1;
                if ((!reference.isEmpty() && (!coordinate(reference, &column, &referenceRow) || referenceRow != row)) || column <= previousColumn)
                    reject("XLSX_CELL_REFERENCE_INVALID", "单元格坐标无效、重复或顺序倒退", row, column);
                previousColumn = column; inCell = true; formula = false; text = false; valueText = false; raw.clear(); inlineText.clear();formulaText.clear();formulaType.clear();formulaIndex.clear();formulaRange.clear();
                cellType = xml.reader.attributes().value("t").toString();
                seenValue = seenInline = seenFormula = false;
                int style = 0;
                const QString styleReference = xml.reader.attributes().value("s").toString();
                if (!styleReference.isEmpty() && !positive(styleReference, 100000, &style, true)) reject("XLSX_CELL_INVALID", "单元格样式索引无效", row, column);
                if (!styleReference.isEmpty() && ((dateStyles.present && style >= dateStyles.count) || (!dateStyles.present && style != 0))) reject("XLSX_STYLE_INVALID", "单元格样式索引超出实际样式集合", row, column);
                dateStyle = dateStyles.dates.contains(style);
            } else if (xml.reader.name() == "f") {
                if (!inCell || parent != "c" || seenFormula) reject("XLSX_CELL_INVALID", "公式 f 必须是 c 的唯一直接子元素", row, column);
                seenFormula = formula = true;
                formulaType=xml.reader.attributes().value("t").toString();formulaIndex=xml.reader.attributes().value("si").toString();formulaRange=xml.reader.attributes().value("ref").toString();
                formulaAttrsValid=true;for(const auto &a:xml.reader.attributes())if(!a.namespaceUri().isEmpty()||(a.name()!="t"&&a.name()!="si"&&a.name()!="ref"))formulaAttrsValid=false;
            } else if (xml.reader.name() == "v") {
                if (!inCell || parent != "c" || seenValue || seenInline || cellType == "inlineStr") reject("XLSX_CELL_INVALID", "值 v 必须是 c 的唯一直接子元素", row, column);
                seenValue = valueText = true;
            } else if (xml.reader.name() == "is") {
                if (!inCell || parent != "c" || seenInline || seenValue || cellType != "inlineStr") reject("XLSX_CELL_INVALID", "inline string is 结构无效", row, column);
                seenInline = true;
            } else if (inCell && xml.reader.name() == "t" && !stack.contains("rPh")) {
                if (!seenInline || (parent != "is" && parent != "r")) reject("XLSX_CELL_INVALID", "inline string t 结构无效", row, column);
                text = true;
            }
        } else if (xml.reader.isCharacters() && inCell && row >= headerRow) {
            if (valueText) raw += xml.reader.text();
            if (text) inlineText += xml.reader.text();
            if (!stack.isEmpty() && stack.last()=="f") formulaText += xml.reader.text();
            if (raw.size() > Import::MaximumFieldUnits || inlineText.size() > Import::MaximumFieldUnits || formulaText.size()>Import::MaximumFieldUnits)
                reject("FIELD_TOO_LONG", "字段超过 2048 个 UTF-16 单元", row, column);
        } else if (xml.reader.isEndElement()) {
            const auto name = xml.reader.name();
            if (spreadsheetNamespace(xml.reader.namespaceUri())) {
                if (name == "v") valueText = false;
                if (name == "t") text = false;
                if (name == "c" && inCell) {
                    if (column >= Import::MaximumColumns) {
                        if (seenValue || seenInline || seenFormula)
                            reject("COLUMN_LIMIT_EXCEEDED", "工作表数据超过 64 列", row, column);
                    } else if (row >= headerRow) {
                        bool allowedFormula=false;
                        if(formula && formulaAttrsValid && deviceTemplate && (column==1 || (sheet.name==QStringLiteral("遥测")&&column==9))) {
                            const int right=sheet.name==QStringLiteral("遥测")?7:6;
                            const QString expected=QStringLiteral("D")+QString::number(row)+QStringLiteral("&")+(right==7?QStringLiteral("H"):QStringLiteral("G"))+QString::number(row);
                            if(formulaType.isEmpty()&&formulaIndex.isEmpty()&&formulaRange.isEmpty()&&formulaText==expected) allowedFormula=true;
                            else if(formulaType=="shared"&&!formulaIndex.isEmpty()) {
                                if(!formulaText.isEmpty()) {
                                    static const QRegularExpression range(QStringLiteral("^([A-Z]+)([0-9]+):([A-Z]+)([0-9]+)$"));
                                    const auto m=range.match(formulaRange);int startCol=-1,startRow=0,endCol=-1,endRow=0;
                                    if(m.hasMatch()&&coordinate(m.captured(1)+m.captured(2),&startCol,&startRow)&&coordinate(m.captured(3)+m.captured(4),&endCol,&endRow)
                                       &&startCol==column&&endCol==column&&startRow==row&&endRow>=row&&!sharedConcats.contains(formulaIndex)&&formulaText==expected) {
                                        sharedConcats.insert(formulaIndex,{startRow,endRow,column,right});allowedFormula=true;
                                    }
                                } else if(formulaRange.isEmpty()&&sharedConcats.contains(formulaIndex)) {
                                    const auto c=sharedConcats.value(formulaIndex);
                                    allowedFormula=c.column==column&&c.right==right&&row>=c.first&&row<=c.last;
                                }
                            }
                            if(allowedFormula)rowConcats.insert(column,right);
                        }
                        const QString value = allowedFormula?QString{}:cellValue(cellType, raw, inlineText, formula, dateStyle, strings, column, &record.errors);
                        if(!formula&&(cellType=="s"||cellType=="str"||cellType=="inlineStr"))rowTextCells.insert(column);
                        if (value.size() > Import::MaximumFieldUnits) reject("FIELD_TOO_LONG", "字段超过 2048 个 UTF-16 单元", row, column);
                        while (record.cells.size() <= column) record.cells.append(QString{});
                        record.cells[column] = value;
                    }
                    inCell = false;
                }
                if (name == "row" && inRow) {
                    inRow = false;
                    for(auto it=rowConcats.cbegin();it!=rowConcats.cend();++it) {
                        if(record.cells.size()<=it.value()||!rowTextCells.contains(3)||!rowTextCells.contains(it.value())||!record.errors.isEmpty()) {
                            record.errors.append(cellIssue(it.key(),"XLSX_FORMULA_UNSUPPORTED", "公式引用无效，不能使用缓存结果"));continue;
                        }
                        const auto value=record.cells[3]+record.cells[it.value()];
                        if(value.size()>Import::MaximumFieldUnits)reject("FIELD_TOO_LONG", "字段超过 2048 个 UTF-16 单元", row, it.key());
                        while(record.cells.size()<=it.key())record.cells.append(QString{});record.cells[it.key()]=value;
                    }
                    if (row == headerRow) {
                        if (!sendHeader(record)) return {};
                        phase(callbacks, "rows");
                    } else if (row > headerRow) {
                        bool nonempty = !record.errors.isEmpty();
                        for (const auto &cell : record.cells) nonempty = nonempty || !cell.isEmpty();
                        if (nonempty) {
                            ++rowsRead;
                            if (!preserveExtraColumns && record.cells.size() > width) {
                                bool outside = false;
                                for (int index = width; index < record.cells.size(); ++index) {
                                    const auto value=record.cells.at(index).trimmed();
                                    if(deviceTemplate&&sheet.name==QStringLiteral("遥测")) {
                                        if(index==9&&rowConcats.contains(9)&&record.cells.size()>1&&record.cells[9]==record.cells[1])continue;
                                        static const QMap<int,QString> notes{{3,QStringLiteral("箱变遥测：16")},{4,QStringLiteral("汇流箱遥测：364")},{5,QStringLiteral("逆变器遥测：60")}};
                                        if(index==12&&!value.isEmpty()&&notes.value(row)==value)continue;
                                    }
                                    if(deviceTemplate&&sheet.name==QStringLiteral("遥信")) {
                                        static const QMap<int,QString> detail{{103,QStringLiteral("防雷失效")},{104,QStringLiteral("断路器闭合")}};
                                        static const QMap<int,QString> notes{{3,QStringLiteral("箱变遥信：25")},{4,QStringLiteral("汇流箱遥信：280")},{5,QStringLiteral("逆变器遥信：26")},{6,QStringLiteral("有效点：331")}};
                                        if(index==7&&!value.isEmpty()&&detail.value(row)==value&&record.cells.size()>1&&record.cells[1].endsWith(value))continue;
                                        if(index==9&&!value.isEmpty()&&notes.value(row)==value)continue;
                                    }
                                    outside = outside || !record.cells.at(index).trimmed().isEmpty();
                                }
                                if (outside) record.errors.append(cellIssue(width, "ROW_COLUMN_COUNT", "数据行在表头列宽以外包含值"));
                                record.cells = record.cells.mid(0, width);
                            }
                            while (record.cells.size() < width) record.cells.append(QString{});
                            const bool more = consume(record);
                            if (callbacks.progress) callbacks.progress(archive.sourceSize(), rowsRead);
                            if (!more) return {};
                        }
                    }
                }
            }
            stack.removeLast();
        }
    }
    if (!root || !sheetData) reject("XLSX_XML_INVALID", "工作表缺少有效 sheetData");
    if (!headerSent && !sendHeader({headerRow, {}, {}})) return {};
    cancellation(callbacks.cancelled);
    return {};
}
void selectionValid(const QString &sheetName, int headerRow, bool optional)
{
    if (headerRow < 1 || headerRow > 1000 || (!optional && sheetName.isEmpty()) || sheetName.size() > 128)
        reject("XLSX_SELECTION_INVALID", "须选择工作表名称，表头行须为 1～1000");
}
Import::Result failed(const Error &error)
{
    Import::Result result;
    result.cancelled = error.cancelled; result.code = error.code; result.message = error.message;
    if (!error.cancelled) {
        result.errorCount = 1;
        result.errors.append(QJsonObject{{"row", error.row}, {"column", error.column < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(error.column)},
                                       {"code", error.code}, {"message", error.message}});
    }
    return result;
}
}

struct XlsxPointTable::Session::Impl {
    QByteArray bytes;
    Import::Callbacks callbacks;
    struct Opened {
        Archive archive;
        Workbook workbook;
        QStringList strings;
        Styles styles;
        bool valuesLoaded = false;
        Opened(const QByteArray &bytes, const Import::Callbacks &callbacks)
            : archive(bytes, callbacks), workbook(archive, callbacks) {
            archive.open();
            workbook.open();
        }
        void loadValues() {
            if (valuesLoaded) return;
            strings = workbook.strings();
            styles = workbook.dateStyles();
            valuesLoaded = true;
        }
    };
    std::unique_ptr<Opened> opened;
    void open() {
        cancellation(callbacks.cancelled);
        if (!opened) opened = std::make_unique<Opened>(bytes, callbacks);
    }
};
XlsxPointTable::Session::Session(QByteArray bytes, Import::Callbacks callbacks)
    : d(std::make_unique<Impl>()) {
    d->bytes = std::move(bytes);
    d->callbacks = std::move(callbacks);
}
XlsxPointTable::Session::~Session() = default;

XlsxPointTable::Inspection XlsxPointTable::inspect(const QByteArray &bytes, const QString &sheetName, int headerRow, const Import::Cancel &cancelled, bool deviceChannelTemplate)
{
    Session session(bytes, {{}, cancelled, {}});
    return session.inspect(sheetName, headerRow, deviceChannelTemplate);
}

XlsxPointTable::Inspection XlsxPointTable::Session::inspect(const QString &sheetName, int headerRow, bool deviceChannelTemplate)
{
    Inspection result;
    result.headerRow = headerRow;
    try {
        selectionValid(sheetName, headerRow, true);
        d->open();
        auto &opened = *d->opened;
        auto &workbook = opened.workbook;
        result.sheets = workbook.sheets();
        if (!sheetName.isEmpty()) {
            const auto sheet = workbook.select(sheetName);
            result.selectedSheet = sheetName;
            opened.loadValues();
            bool header = true;
            worksheet(opened.archive, sheet, headerRow, opened.strings, opened.styles, d->callbacks, [&](const Import::Record &record) {
                if (!record.errors.isEmpty()) {
                    const auto error = record.errors.first().toObject();
                    reject(error.value("code").toString(), error.value("message").toString(), record.row, error.value("column").toInt(-1));
                }
                if (header) {
                    header = false;
                    for (int index = 0; index < record.cells.size(); ++index) result.headers.append(QJsonObject{{"index", index}, {"name", record.cells.at(index)}});
                    if (record.cells.isEmpty()) return false;
                } else result.sampleRows.append(QJsonObject{{"row", record.row}, {"cells", QJsonArray::fromStringList(record.cells)}});
                return result.sampleRows.size() < 5;
            }, deviceChannelTemplate);
        }
        result.valid = true;
    } catch (const Failure &failure) {
        result.cancelled = failure.error.cancelled; result.code = failure.error.code; result.message = failure.error.message;
        if (failure.error.row > 0) result.message = QStringLiteral("工作表第 %1 行").arg(failure.error.row)
            + (failure.error.column < 0 ? QString{} : QStringLiteral("、第 %1 列").arg(failure.error.column + 1)) + QStringLiteral("：") + result.message;
    }
    return result;
}

Import::Result XlsxPointTable::build(const Import::Request &request, const Import::Callbacks &callbacks)
{
    try {
        selectionValid(request.sheetName, request.headerRow, false);
        Archive archive(request.content, callbacks); archive.open();
        Workbook workbook(archive, callbacks); workbook.open();
        const auto sheet = workbook.select(request.sheetName);
        const auto strings = workbook.strings();
        const auto dateStyles = workbook.dateStyles();
        auto result = Import::buildRecords(request, [&](const std::function<bool(const Import::Record &)> &consume) {
            try { return worksheet(archive, sheet, request.headerRow, strings, dateStyles, callbacks, consume); }
            catch (const Failure &failure) { return failure.error; }
        }, callbacks);
        if (result.valid) phase(callbacks, "complete");
        return result;
    } catch (const Failure &failure) { return failed(failure.error); }
}

PointTableImport::ReadError XlsxPointTable::readRecords(const QByteArray &bytes,
    const QString &sheetName, int headerRow,
    const std::function<bool(const PointTableImport::Record &)> &consume,
    const PointTableImport::Callbacks &callbacks, bool deviceChannelTemplate)
{
    Session session(bytes, callbacks);
    return session.readRecords(sheetName, headerRow, consume, deviceChannelTemplate);
}

PointTableImport::ReadError XlsxPointTable::Session::readRecords(const QString &sheetName, int headerRow,
    const std::function<bool(const PointTableImport::Record &)> &consume, bool deviceChannelTemplate, bool preserveExtraColumns)
{
    try {
        selectionValid(sheetName, headerRow, false);
        d->open();
        auto &opened = *d->opened;
        const auto sheet = opened.workbook.select(sheetName);
        opened.loadValues();
        return worksheet(opened.archive, sheet, headerRow, opened.strings, opened.styles,
            d->callbacks, consume, deviceChannelTemplate, preserveExtraColumns);
    } catch (const Failure &failure) { return failure.error; }
}
} // namespace powercomm::pointtable
