#include "application/xlsxpointtable.h"

#include <QJsonDocument>
#include <QSet>
#include <QtEndian>
#include <QtTest>
#include <zlib.h>

using namespace PowerCommForwarder;
namespace {
const QByteArray Main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const QByteArray Office = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const QByteArray Package = "http://schemas.openxmlformats.org/package/2006/relationships";
struct Part {
    QByteArray name, data;
    bool compressed = true, descriptor = false;
    qint64 declared = -1;
};
void put16(QByteArray *bytes, quint16 value) { char data[2]; qToLittleEndian(value, data); bytes->append(data, 2); }
void put32(QByteArray *bytes, quint32 value) { char data[4]; qToLittleEndian(value, data); bytes->append(data, 4); }
QByteArray deflated(const QByteArray &input)
{
    z_stream stream{};
    if (deflateInit2(&stream, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
    QByteArray output(int(compressBound(input.size())), Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.constData())); stream.avail_in = input.size();
    stream.next_out = reinterpret_cast<Bytef *>(output.data()); stream.avail_out = output.size();
    const int status = deflate(&stream, Z_FINISH);
    output.resize(stream.total_out); deflateEnd(&stream);
    return status == Z_STREAM_END ? output : QByteArray{};
}
QByteArray zip(const QList<Part> &parts)
{
    QByteArray local, central;
    for (const auto &part : parts) {
        const QByteArray data = part.compressed ? deflated(part.data) : part.data;
        const quint32 crc = quint32(crc32(0, reinterpret_cast<const Bytef *>(part.data.constData()), part.data.size()));
        const quint32 size = part.declared < 0 ? quint32(part.data.size()) : quint32(part.declared);
        const quint32 offset = local.size(); const quint16 flags = part.descriptor ? 8 : 0, method = part.compressed ? 8 : 0;
        put32(&local, 0x04034b50); put16(&local, 20); put16(&local, flags); put16(&local, method); put32(&local, 0);
        put32(&local, part.descriptor ? 0 : crc); put32(&local, part.descriptor ? 0 : data.size()); put32(&local, part.descriptor ? 0 : size);
        put16(&local, part.name.size()); put16(&local, 0); local += part.name; local += data;
        if (part.descriptor) {put32(&local, 0x08074b50); put32(&local, crc); put32(&local, data.size()); put32(&local, size);}
        put32(&central, 0x02014b50); put16(&central, 20); put16(&central, 20); put16(&central, flags); put16(&central, method); put32(&central, 0);
        put32(&central, crc); put32(&central, data.size()); put32(&central, size); put16(&central, part.name.size());
        put16(&central, 0); put16(&central, 0); put16(&central, 0); put16(&central, 0); put32(&central, 0); put32(&central, offset); central += part.name;
    }
    QByteArray result = local + central;
    put32(&result, 0x06054b50); put16(&result, 0); put16(&result, 0); put16(&result, parts.size()); put16(&result, parts.size());
    put32(&result, central.size()); put32(&result, local.size()); put16(&result, 0);
    return result;
}
QByteArray escaped(QByteArray value) { value.replace("&", "&amp;"); value.replace("<", "&lt;"); value.replace(">", "&gt;"); value.replace("\"", "&quot;"); return value; }
QByteArray inlineCell(const QByteArray &coordinate, const QByteArray &text)
{
    return "<c r=\"" + coordinate + "\" t=\"inlineStr\"><is><t>" + escaped(text) + "</t></is></c>";
}
QByteArray numericCell(const QByteArray &coordinate, const QByteArray &number, const QByteArray &extra = {})
{
    return "<c r=\"" + coordinate + "\"" + extra + "><v>" + number + "</v></c>";
}
QByteArray header(int row = 3)
{
    QByteArray cells;
    const QList<QByteArray> names{"ID", "Name", "TI", "Input", "Output", "Unit", "Description"};
    for (int index = 0; index < names.size(); ++index) cells += inlineCell(QByteArray(1, char('A' + index)) + QByteArray::number(row), names.at(index));
    cells += "<c r=\"BL" + QByteArray::number(row) + "\" s=\"0\"/>";
    return "<row r=\"" + QByteArray::number(row) + "\">" + cells + "</row>";
}
QByteArray dataRow(int row, QByteArray id, int ioa, QByteArray type = "1", QByteArray input = {})
{
    const QByteArray r = QByteArray::number(row);
    if (input.isEmpty()) input = QByteArray::number(ioa);
    return "<row r=\"" + r + "\">" + inlineCell("A" + r, id) + inlineCell("B" + r, "Point") + numericCell("C" + r, type)
        + numericCell("D" + r, input) + numericCell("E" + r, QByteArray::number(ioa + 10000)) + "</row>";
}
QList<Part> parts(QByteArray rows = header() + dataRow(5, "p1", 10), QByteArray sheetName = "Points", bool strict = false)
{
    const QByteArray main = strict ? QByteArray("http://purl.oclc.org/ooxml/spreadsheetml/main") : Main;
    const QByteArray office = strict ? QByteArray("http://purl.oclc.org/ooxml/officeDocument/relationships") : Office;
    return {
        {"[Content_Types].xml", "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Override PartName=\"/custom/book.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/><Override PartName=\"/tables/actual.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/><Override PartName=\"/strings/text.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/><Override PartName=\"/styles/custom.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>"},
        {"_rels/.rels", "<Relationships xmlns=\"" + Package + "\"><Relationship Id=\"book\" Type=\"" + office + "/officeDocument\" Target=\"custom/book.xml\"/></Relationships>"},
        {"custom/book.xml", "<workbook xmlns=\"" + main + "\" xmlns:r=\"" + office + "\"><sheets><sheet name=\"" + escaped(sheetName) + "\" sheetId=\"1\" r:id=\"data\"/></sheets></workbook>"},
        {"custom/_rels/book.xml.rels", "<Relationships xmlns=\"" + Package + "\"><Relationship Id=\"data\" Type=\"" + office + "/worksheet\" Target=\"../tables/actual.xml\"/></Relationships>"},
        {"tables/actual.xml", "<worksheet xmlns=\"" + main + "\"><dimension ref=\"A1:XFD1048576\"/><sheetData>" + rows + "</sheetData></worksheet>"},
    };
}
QJsonObject base()
{
    return {{"schemaVersion", 6}, {"id", "base"}, {"name", "Base"}, {"extension", QJsonObject{{"retain", true}}},
        {"points", QJsonArray{QJsonObject{{"id", "old"}, {"name", "Old"}, {"kind", 0}, {"valueType", 0}, {"vendor", 19}}}},
        {"channels", QJsonArray{
            QJsonObject{{"id", "input"}, {"name", "Input"}, {"protocol", 0}, {"role", 0}, {"enabled", true}, {"config", QJsonObject{{"type", "iec104-client"}}}},
            QJsonObject{{"id", "output"}, {"name", "Output"}, {"protocol", 0}, {"role", 1}, {"enabled", true}, {"config", QJsonObject{{"type", "iec104-server"}}}}}},
        {"bindings", QJsonArray{}}, {"mappingGroups", QJsonArray{QJsonObject{{"id", "group"}, {"vendor", true}}}}, {"mappings", QJsonArray{}}, {"forwardRules", QJsonArray{}}};
}
PointTableImport::Request request(const QList<Part> &source = parts())
{
    PointTableImport::Request value;
    value.content = zip(source); value.baseProject = QJsonDocument(base()).toJson(QJsonDocument::Compact);
    value.mapping = {{"id", 0}, {"name", 1}, {"type", 2}, {"inputIoa", 3}, {"outputIoa", 4}, {"unit", 5}, {"description", 6}};
    value.inputChannelId = "input"; value.outputChannelId = "output"; value.sheetName = "Points"; value.headerRow = 3;
    return value;
}
QSet<QString> codes(const PointTableImport::Result &result)
{
    QSet<QString> resultCodes;
    for (const auto &error : result.errors) resultCodes.insert(error.toObject().value("code").toString());
    return resultCodes;
}
void addRelation(QList<Part> *source, const QByteArray &relationship)
{
    (*source)[3].data.replace("</Relationships>", relationship + "</Relationships>");
}
}

class XlsxPointTableTests : public QObject {
    Q_OBJECT
private slots:
    void sharedSessionOwnsInputAndRechecksSelectionCancellationAndTail()
    {
        QByteArray rows=header();
        for(int row=4;row<=10;++row)rows+=dataRow(row,"p"+QByteArray::number(row),row);
        rows+="<row r=\"11\"><c r=\"A11\"><f>1+1</f><v>2</v></c></row>";
        auto bytes=zip(parts(rows));
        bool cancelled=false;int archives=0;
        PointTableImport::Callbacks callbacks;
        callbacks.cancelled=[&]{return cancelled;};
        callbacks.phase=[&](const QString &phase){if(phase=="archive")++archives;};
        XlsxPointTable::Session session(bytes,callbacks);
        bytes.fill('x'); // Later caller edits must not replace this session's input.
        QVERIFY(session.inspect().valid);
        const auto preview=session.inspect("Points",3);QVERIFY(preview.valid);QCOMPARE(preview.sampleRows.size(),5);
        QVERIFY(!session.inspect("Missing",3).valid);
        QJsonArray errors;int seen=0;
        const auto read=[&]{return session.readRecords("Points",3,[&](const PointTableImport::Record &record){
            ++seen;for(const auto &error:record.errors)errors.append(error);return true;
        });};
        QVERIFY(read().code.isEmpty());QCOMPARE(seen,9);
        QCOMPARE(errors.size(),1);QCOMPARE(errors.first().toObject()["code"],"XLSX_FORMULA_UNSUPPORTED");
        QCOMPARE(archives,1);
        cancelled=true;QVERIFY(session.inspect().cancelled);QVERIFY(read().cancelled);
        cancelled=false;QVERIFY(session.inspect("Points",3).valid);QCOMPARE(archives,1);
        XlsxPointTable::Session changed(bytes);QVERIFY(!changed.inspect().valid);
    }
    void sharedSessionMatchesIndependentReadsAcrossSheetsAndHeaders()
    {
        auto source=parts();
        source[2].data.replace("</sheets>","<sheet name=\"Second\" sheetId=\"2\" r:id=\"second\"/></sheets>");
        source[3].data.replace("</Relationships>","<Relationship Id=\"second\" Type=\""+Office+"/worksheet\" Target=\"../tables/second.xml\"/></Relationships>");
        source[0].data.replace("</Types>","<Override PartName=\"/tables/second.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/></Types>");
        auto second=source[4];second.name="tables/second.xml";second.data.replace("p1","other");source.append(second);
        const auto bytes=zip(source);XlsxPointTable::Session session(bytes);
        for(const auto &sheet:{QString("Points"),QString("Second")}) {
            for(int headerRow=1;headerRow<=5;++headerRow) {
                const auto full=XlsxPointTable::inspect(bytes,sheet,headerRow),shared=session.inspect(sheet,headerRow);
                QCOMPARE(shared.valid,full.valid);QCOMPARE(shared.code,full.code);QCOMPARE(shared.message,full.message);
                QCOMPARE(shared.headers,full.headers);QCOMPARE(shared.sampleRows,full.sampleRows);
            }
            QJsonArray standalone,reused;
            auto consume=[](QJsonArray &result){return [&result](const PointTableImport::Record &row){
                result.append(QJsonObject{{"row",row.row},{"cells",QJsonArray::fromStringList(row.cells)},{"errors",row.errors}});return true;
            };};
            QVERIFY(XlsxPointTable::readRecords(bytes,sheet,3,consume(standalone)).code.isEmpty());
            QVERIFY(session.readRecords(sheet,3,consume(reused)).code.isEmpty());QCOMPARE(reused,standalone);
        }
    }
    void discoverySelectionAndRealSparseCoordinates()
    {
        const auto file = zip(parts(header() + dataRow(5, "003", 10) + "<row r=\"6\"><c r=\"G6\"/></row>" + dataRow(9, "p2", 11, "13"), QStringLiteral("点表 α").toUtf8()));
        const auto discovered = XlsxPointTable::inspect(file);
        QVERIFY2(discovered.valid, qPrintable(discovered.message)); QCOMPARE(discovered.selectedSheet, QString{});
        QCOMPARE(discovered.sheets, QJsonArray({QJsonObject{{"name", QStringLiteral("点表 α")}, {"state", "visible"}}}));
        QVERIFY(discovered.headers.isEmpty()); QVERIFY(discovered.sampleRows.isEmpty());
        const auto inspected = XlsxPointTable::inspect(file, QStringLiteral("点表 α"), 3);
        QVERIFY2(inspected.valid, qPrintable(inspected.message)); QCOMPARE(inspected.headers.size(), 7);
        QCOMPARE(inspected.sampleRows.size(), 2); QCOMPARE(inspected.sampleRows.at(0).toObject().value("row").toInt(), 5);
        QCOMPARE(inspected.sampleRows.at(1).toObject().value("row").toInt(), 9);
        QCOMPARE(inspected.sampleRows.first().toObject().value("cells").toArray().at(5).toString(), QString{});
        auto value = request(); value.content = file; value.sheetName = QStringLiteral("点表 α");
        const auto result = XlsxPointTable::build(value);
        QVERIFY2(result.valid, qPrintable(result.message)); QCOMPARE(result.rowCount, 2);
        QCOMPARE(result.previewRows.first().toObject().value("id").toString(), QStringLiteral("003"));
        QCOMPARE(result.previewRows.at(1).toObject().value("row").toInt(), 9);
        QCOMPARE(result.project.value("points").toArray().first(), base().value("points").toArray().first());
        for (const QString key : {"channels", "mappingGroups", "mappings", "forwardRules", "extension"}) QCOMPARE(result.project.value(key), base().value(key));
        QCOMPARE(result.project.value("bindings").toArray().size(), 4);
    }
    void strictNamespaceStoredDescriptorSharedAndRichStrings()
    {
        auto source = parts(header() + "<row r=\"7\"><c r=\"A7\" t=\"s\"><v>0</v></c><c r=\"B7\" t=\"s\"><v>1</v></c>"
            + numericCell("C7", "1.0") + numericCell("D7", "6.1E1") + numericCell("E7", "62.000") + "</row>", "Points", true);
        addRelation(&source, "<Relationship Id=\"strings\" Type=\"http://purl.oclc.org/ooxml/officeDocument/relationships/sharedStrings\" Target=\"../strings/text.xml\"/>");
        source.append(Part{"strings/text.xml", "<sst xmlns=\"http://purl.oclc.org/ooxml/spreadsheetml/main\"><si><t>p-rich</t></si><si><r><t>中文</t></r><r><t xml:space=\"preserve\"> name</t></r><rPh sb=\"0\" eb=\"1\"><t>ignore phonetics</t></rPh></si></sst>"});
        source[0].compressed = false; source[4].descriptor = true;
        const auto result = XlsxPointTable::build(request(source));
        QVERIFY2(result.valid, qPrintable(result.message)); const auto row = result.previewRows.first().toObject();
        QCOMPARE(row.value("name").toString(), QStringLiteral("中文 name")); QCOMPARE(row.value("inputIoa").toInt(), 61); QCOMPARE(row.value("outputIoa").toInt(), 62);
        auto descriptorSource = parts(); descriptorSource[4].descriptor = true;
        QByteArray unsignedDescriptor = zip(descriptorSource);
        const auto originalCentral = qFromLittleEndian<quint32>(unsignedDescriptor.constData() + unsignedDescriptor.size() - 6);
        QCOMPARE(qFromLittleEndian<quint32>(unsignedDescriptor.constData() + originalCentral - 16), quint32(0x08074b50));
        unsignedDescriptor.remove(originalCentral - 16, 4);
        qToLittleEndian<quint32>(originalCentral - 4, unsignedDescriptor.data() + unsignedDescriptor.size() - 6);
        auto unsignedRequest = request(); unsignedRequest.content = unsignedDescriptor;
        QVERIFY2(XlsxPointTable::build(unsignedRequest).valid, "Unsigned data descriptor must remain supported");
    }
    void headerMappingBoundsAndEmptyHeader()
    {
        const auto file = zip(parts());
        QVERIFY(XlsxPointTable::inspect(file, "Points", 2).valid); QVERIFY(XlsxPointTable::inspect(file, "Points", 2).headers.isEmpty());
        auto value = request(); value.headerRow = 2;
        const auto empty = XlsxPointTable::build(value); QVERIFY(!empty.valid); QCOMPARE(empty.code, QString("EMPTY_HEADER")); QCOMPARE(empty.rowCount, 0);
        QCOMPARE(XlsxPointTable::inspect(file, "Missing").code, QString("XLSX_SHEET_NOT_FOUND"));
        QCOMPARE(XlsxPointTable::inspect(file, "Points", 0).code, QString("XLSX_SELECTION_INVALID"));
        QCOMPARE(XlsxPointTable::inspect(file, "Points", 1001).code, QString("XLSX_SELECTION_INVALID"));
        QVERIFY(!XlsxPointTable::inspect(zip(parts(header(), QByteArray(129, 'x')))).valid);
        value = request(); value.mapping.insert("id", 7); QCOMPARE(XlsxPointTable::build(value).code, QString("MAPPING_INVALID"));
        auto source = parts(header()); source[4].data.replace("<t>Name</t>", "<t>ID</t>");
        const auto inspected = XlsxPointTable::inspect(zip(source), "Points", 3);
        QVERIFY(inspected.valid); QCOMPARE(inspected.headers.at(1).toObject().value("name").toString(), QString("ID"));
    }
    void formulasErrorsDatesAndExactIntegerConversionNeverPartiallyCommit()
    {
        QByteArray rows = header() + dataRow(5, "good", 10);
        rows += dataRow(8, "fraction1", 11, "1.00000000000000001");
        rows += dataRow(10, "fraction2", 12, "1", "60.99999999999999999");
        rows += "<row r=\"12\">" + inlineCell("A12", "formula") + inlineCell("B12", "Name") + numericCell("C12", "1")
            + "<c r=\"D12\"><f>1+2</f><v>3</v></c>" + numericCell("E12", "1012") + "</row>";
        rows += "<row r=\"14\">" + inlineCell("A14", "error") + inlineCell("B14", "Name") + numericCell("C14", "1")
            + "<c r=\"D14\" t=\"e\"><v>#VALUE!</v></c>" + numericCell("E14", "1014") + "</row>";
        rows += "<row r=\"16\">" + inlineCell("A16", "date") + inlineCell("B16", "Name") + numericCell("C16", "1")
            + "<c r=\"D16\" t=\"d\"><v>2026-10-03</v></c>" + numericCell("E16", "1016") + "</row>";
        const auto result = XlsxPointTable::build(request(parts(rows)));
        QVERIFY(!result.valid); QVERIFY(result.project.isEmpty()); QCOMPARE(result.rowCount, 6); QCOMPARE(result.validRows, 1);
        const auto errors = codes(result);
        for (const QString code : {"TYPE_UNSUPPORTED", "INPUT_IOA_INVALID", "XLSX_FORMULA_UNSUPPORTED", "XLSX_ERROR_CELL", "XLSX_DATE_UNSUPPORTED"}) QVERIFY(errors.contains(code));
        QCOMPARE(result.previewRows.at(1).toObject().value("row").toInt(), 8);
        auto headerFormula = parts(header()); headerFormula[4].data.replace("<t>ID</t>", "<t>ID</t><f>1</f>");
        const auto rejected = XlsxPointTable::build(request(headerFormula)); QVERIFY(!rejected.valid); QCOMPARE(rejected.rowCount, 0);
    }
    void numericDateStylesAreRejectedButQuotedUnitFormatsAreNot()
    {
        auto source = parts(header() + dataRow(5, "p1", 10));
        addRelation(&source, "<Relationship Id=\"styles\" Type=\"" + Office + "/styles\" Target=\"../styles/custom.xml\"/>");
        source.append(Part{"styles/custom.xml", "<styleSheet xmlns=\"" + Main + "\"><numFmts count=\"1\"><numFmt numFmtId=\"164\" formatCode=\"0.00&amp;quot;ms&amp;quot;\"/></numFmts><cellXfs count=\"3\"><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/><xf numFmtId=\"164\"/></cellXfs></styleSheet>"});
        source.last().data.replace("&amp;quot;", "&quot;");
        source[4].data.replace("r=\"D5\"", "r=\"D5\" s=\"1\"");
        QVERIFY(codes(XlsxPointTable::build(request(source))).contains("XLSX_DATE_UNSUPPORTED"));
        source[4].data.replace("s=\"1\"", "s=\"2\""); QVERIFY(XlsxPointTable::build(request(source)).valid);
    }
    void malformedNestedCellsAndStylesCannotBypassValidation()
    {
        const QList<QByteArray> malformedValues{
            "<c r=\"D5\"><c><v>10</v></c><f>99+1</f><v>100</v></c>",
            "<c r=\"D5\"><v>1<v>0</v>999</v></c>",
            "<c r=\"D5\"><v>1</v><v>0</v></c>",
            "<c r=\"D5\" t=\"inlineStr\"><v>10</v></c>"};
        for (const auto &cell : malformedValues) {
            auto source = parts(); source[4].data.replace(numericCell("D5", "10"), cell);
            const auto result = XlsxPointTable::build(request(source));
            QVERIFY(!result.valid); QCOMPARE(result.code, QString("XLSX_CELL_INVALID")); QVERIFY(result.project.isEmpty());
        }
        auto source = parts(); source[4].data.replace("</row></sheetData>", "<c r=\"G5\" t=\"unknown\"><v/></c></row></sheetData>");
        QVERIFY(codes(XlsxPointTable::build(request(source))).contains("XLSX_CELL_UNSUPPORTED"));
        source = parts(); source[4].data.replace("<sheetData>", "<e:sheetData xmlns:e=\"urn:invalid\">"); source[4].data.replace("</sheetData>", "</e:sheetData>");
        QVERIFY(!XlsxPointTable::build(request(source)).valid);
        source = parts(); source[0].data.replace("spreadsheetml.worksheet+xml", "application/json");
        QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_CONTENT_TYPE_INVALID"));
        source = parts(); addRelation(&source, "<Relationship Id=\"styles\" Type=\"" + Office + "/styles\" Target=\"../styles/custom.xml\"/>");
        source.append(Part{"styles/custom.xml", "<styleSheet xmlns=\"" + Main + "\"><cellXfs><xf numFmtId=\"0\"/><xf numFmtId=\"14\"/></cellXfs></styleSheet>"});
        source[4].data.replace("r=\"D5\"", "r=\"D5\" s=\"999\"");
        QCOMPARE(XlsxPointTable::build(request(source)).code, QString("XLSX_STYLE_INVALID"));
        source[4].data.replace("s=\"999\"", "s=\"0\"");
        source.last().data = "<styleSheet xmlns=\"" + Main + "\"><cellStyleXfs><xf numFmtId=\"14\"/></cellStyleXfs><cellXfs><xf xfId=\"0\" numFmtId=\"0\" applyNumberFormat=\"0\"/></cellXfs></styleSheet>";
        QVERIFY(codes(XlsxPointTable::build(request(source))).contains("XLSX_DATE_UNSUPPORTED"));
        source = parts(header() + dataRow(1048576, "last", 10) + "<row><c t=\"inlineStr\"><is><t>overflow</t></is></c></row>");
        QCOMPARE(XlsxPointTable::build(request(source)).code, QString("XLSX_ROW_INVALID"));
        source = parts(); source[4].data.replace(numericCell("D5", "10"), "<c r=\"D5\"><f>1+2</f><v>3</v></c>");
        const auto inspected = XlsxPointTable::inspect(zip(source), "Points", 3);
        QCOMPARE(inspected.code, QString("XLSX_FORMULA_UNSUPPORTED")); QVERIFY(inspected.message.contains("第 5 行")); QVERIFY(inspected.message.contains("第 4 列"));
    }
    void rowColumnAndFieldLimitsPreservePhysicalPositions()
    {
        auto outside = parts(header() + dataRow(5, "p1", 10)); outside[4].data.replace("</row></sheetData>", inlineCell("H5", "outside") + "</row></sheetData>");
        const auto result = XlsxPointTable::build(request(outside)); QVERIFY(!result.valid); QVERIFY(codes(result).contains("ROW_COLUMN_COUNT"));
        auto spaces = parts(header() + dataRow(5, "p1", 10)); spaces[4].data.replace("</row></sheetData>", inlineCell("H5", "  ") + "</row></sheetData>");
        const auto whitespace = XlsxPointTable::build(request(spaces)); QVERIFY2(whitespace.valid, qPrintable(whitespace.message)); QVERIFY(!codes(whitespace).contains("ROW_COLUMN_COUNT"));
        auto tooWide = parts(header() + dataRow(5, "p1", 10)); tooWide[4].data.replace("</row></sheetData>", inlineCell("BM5", "wide") + "</row></sheetData>");
        QCOMPARE(XlsxPointTable::build(request(tooWide)).code, QString("COLUMN_LIMIT_EXCEEDED"));
        auto styled = parts(header() + dataRow(5, "p1", 10)); styled[4].data.replace("</row></sheetData>", "<c r=\"EB5\" s=\"0\"/></row></sheetData>");
        QVERIFY(XlsxPointTable::build(request(styled)).valid);
        styled[4].data.replace("<c r=\"EB5\" s=\"0\"/>", "<c r=\"EB5\" s=\"0\"><v>1</v></c>");
        QCOMPARE(XlsxPointTable::build(request(styled)).code, QString("COLUMN_LIMIT_EXCEEDED"));
        auto field = parts(header() + dataRow(5, QByteArray(2048, 'x'), 10)); QVERIFY(XlsxPointTable::build(request(field)).valid);
        field = parts(header() + dataRow(5, QByteArray(2049, 'x'), 10)); QCOMPARE(XlsxPointTable::build(request(field)).code, QString("FIELD_TOO_LONG"));
        auto duplicate = parts(header() + dataRow(5, "p1", 10) + dataRow(5, "p2", 11));
        QCOMPARE(XlsxPointTable::build(request(duplicate)).code, QString("XLSX_ROW_INVALID"));
    }
    void tenThousandNonemptyRowsAndCompressedProgressCancellation()
    {
        QByteArray rows = header();
        for (int index = 0; index < 10000; ++index) rows += dataRow(5 + index * 2, "p" + QByteArray::number(index), index);
        auto value = request(parts(rows));
        qint64 previous = 0; int previousRows = 0; QStringList phases;
        PointTableImport::Callbacks callbacks;
        callbacks.progress = [&](qint64 bytes, int count) {QVERIFY(bytes >= previous); QVERIFY(bytes <= value.content.size()); QVERIFY(count >= previousRows); previous = bytes; previousRows = count;};
        callbacks.phase = [&](const QString &phase) {phases.append(phase);};
        const auto valid = XlsxPointTable::build(value, callbacks);
        QVERIFY2(valid.valid, qPrintable(valid.message)); QCOMPARE(valid.rowCount, 10000); QCOMPARE(previousRows, 10000); QCOMPARE(previous, value.content.size());
        QCOMPARE(phases.last(), QString("complete")); QVERIFY(phases.contains("archive")); QVERIFY(phases.contains("rows"));
        value = request(parts(rows + dataRow(25000, "overflow", 30000)));
        const auto tooMany = XlsxPointTable::build(value); QVERIFY(!tooMany.valid); QCOMPARE(tooMany.code, QString("ROW_LIMIT_EXCEEDED")); QVERIFY(tooMany.project.isEmpty());
        bool cancel = false; callbacks = {};
        callbacks.cancelled = [&] {return cancel;}; callbacks.progress = [&](qint64, int count) {if (count >= 2) cancel = true;};
        const auto cancelled = XlsxPointTable::build(value, callbacks); QVERIFY(cancelled.cancelled); QVERIFY(cancelled.project.isEmpty());
        QVERIFY(XlsxPointTable::inspect(value.content, {}, 1, [] {return true;}).cancelled);
    }
    void unsafeZipHeadersCrcAndExpansionAreRejected()
    {
        const auto valid = request().content;
        QCOMPARE(XlsxPointTable::inspect("not a zip").code, QString("XLSX_ZIP_INVALID"));
        auto malformed = valid; malformed.chop(1); QCOMPARE(XlsxPointTable::inspect(malformed).code, QString("XLSX_ZIP_INVALID"));
        auto source = parts(); source.append(source.first()); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_DUPLICATE_PART"));
        source = parts(); source.append(Part{"../escape", "x"}); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_UNSAFE_PATH"));
        source = parts(); source.append(Part{"large", "x", true, false, XlsxPointTable::MaximumPartBytes + 1}); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_EXPANSION_LIMIT"));
        source = parts(); source.append(Part{"mismatch", "x", true, false, 0}); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_EXPANSION_LIMIT"));
        source = parts(); for (int index = 0; index < 252; ++index) source.append(Part{"extras/p" + QByteArray::number(index), ""});
        QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_ENTRY_LIMIT"));
        source = parts(); source[0].compressed = false; malformed = zip(source); const int start = 30 + source[0].name.size(); malformed[start] = 'X';
        QCOMPARE(XlsxPointTable::inspect(malformed).code, QString("XLSX_CRC_INVALID"));
        malformed = valid; qToLittleEndian<quint16>(1, malformed.data() + 6); QCOMPARE(XlsxPointTable::inspect(malformed).code, QString("XLSX_ZIP_INVALID"));
    }
    void dtdMacrosExternalRelationshipsAndBoundedInspection()
    {
        auto source = parts(); source[2].data.prepend("<!DOCTYPE workbook [<!ENTITY name 'Injected'>]>");
        QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_XML_UNSUPPORTED"));
        source = parts(); source.append(Part{"xl/vbaProject.bin", "macro"}); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_MACROS_UNSUPPORTED"));
        source = parts(); addRelation(&source, "<Relationship Id=\"macro\" Type=\"" + Office + "/vbaProject\" Target=\"../binary/renamed.bin\"/>");
        source.append(Part{"binary/renamed.bin", "macro"}); QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_MACROS_UNSUPPORTED"));
        source = parts(); source.append(Part{"tables/_rels/actual.xml.rels", "<Relationships xmlns=\"" + Package + "\"><Relationship Id=\"url\" Type=\"" + Office + "/hyperlink\" Target=\"https://example.invalid/\" TargetMode=\"External\"/></Relationships>"});
        QCOMPARE(XlsxPointTable::inspect(zip(source)).code, QString("XLSX_EXTERNAL_UNSUPPORTED"));
        QByteArray rows = header(); for (int index = 0; index < 5; ++index) rows += dataRow(5 + index, "p" + QByteArray::number(index), index);
        rows += "<row r=\"20\"><c r=\"A20\"><f>1</f><v>1</v></c></row>";
        const auto file = zip(parts(rows)); const auto inspected = XlsxPointTable::inspect(file, "Points", 3);
        QVERIFY(inspected.valid); QCOMPARE(inspected.sampleRows.size(), 5);
        auto value = request(); value.content = file; QVERIFY(!XlsxPointTable::build(value).valid);
    }
};

QTEST_GUILESS_MAIN(XlsxPointTableTests)
#include "xlsxpointtable_tests.moc"
