#include "application/pointtableimport.h"

#include <QJsonDocument>
#include <QSet>
#include <QStringList>
#include <QtTest>

using Import = PowerCommForwarder::PointTableImport;

namespace {
QJsonObject baseProject()
{
    return {{"schemaVersion", 6}, {"extension", QJsonObject{{"vendor", "preserve"}}},
        {"points", QJsonArray{QJsonObject{{"id", "existing"}, {"name", "Existing"}, {"kind", 0}, {"valueType", 0}, {"vendorPoint", 7}}}},
        {"channels", QJsonArray{
            QJsonObject{{"id", "input"}, {"name", "Input"}, {"enabled", true}, {"protocol", 0}, {"role", 0},
                {"config", QJsonObject{{"type", "iec104-client"}, {"remoteAddress", "127.0.0.1"}, {"port", 2404}, {"commonAddress", 1}, {"extension", true}}},
                {"requestQueue", QJsonObject{{"capacity", 17}}}},
            QJsonObject{{"id", "output"}, {"name", "Output"}, {"enabled", true}, {"protocol", 0}, {"role", 1},
                {"config", QJsonObject{{"type", "iec104-server"}, {"listenAddress", "127.0.0.1"}, {"port", 2405}, {"commonAddress", 1}}}},
            QJsonObject{{"id", "opaque"}, {"name", "Other"}, {"enabled", false}, {"protocol", 3}, {"role", 3},
                {"config", QJsonObject{{"type", "udp-receiver"}, {"opaque", QJsonArray{1, 2}}}}}}},
        {"bindings", QJsonArray{
            QJsonObject{{"id", "legacy-in"}, {"pointId", "existing"}, {"channelId", "input"}, {"mode", 0}, {"enabled", false},
                {"address", QJsonObject{{"type", "iec104"}, {"ioa", 100000}, {"typeId", 1}}}},
            QJsonObject{{"id", "legacy-out"}, {"pointId", "existing"}, {"channelId", "output"}, {"mode", 1}, {"enabled", false},
                {"address", QJsonObject{{"type", "iec104"}, {"ioa", 200000}, {"typeId", 1}}}}}},
        {"mappingGroups", QJsonArray{QJsonObject{{"id", "original"}, {"name", "Original"}, {"enabled", true}}}},
        {"mappings", QJsonArray{QJsonObject{{"id", "disabled-extension"}, {"enabled", false}, {"extension", "keep"}}}},
        {"forwardRules", QJsonArray{QJsonObject{{"id", "route"}, {"sourceChannelId", "input"}, {"targetChannelId", "output"}, {"mappingGroupId", "original"}, {"enabled", true}, {"extension", 3}}}},
        {"forwardConflictPolicy", 0}, {"channelFailurePolicy", 1}};
}

QByteArray record(const QStringList &cells, QChar delimiter = QChar(','))
{
    QStringList escaped;
    for (auto cell : cells) {cell.replace(QChar('"'), QStringLiteral("\"\"")); escaped.append(QChar('"') + cell + QChar('"'));}
    return escaped.join(delimiter).toUtf8() + "\r\n";
}

Import::Request request(QByteArray content = QByteArray("id,name,type,inputIoa,outputIoa\r\np,Point,1,0,1\r\n"))
{
    Import::Request result;
    result.content = std::move(content);
    result.baseProject = QJsonDocument(baseProject()).toJson(QJsonDocument::Compact);
    result.mapping = {{"id", 0}, {"name", 1}, {"type", 2}, {"inputIoa", 3}, {"outputIoa", 4}};
    result.inputChannelId = QStringLiteral("input"); result.outputChannelId = QStringLiteral("output");
    return result;
}

QSet<QString> codes(const Import::Result &result)
{
    QSet<QString> values;
    for (const auto &error : result.errors) values.insert(error.toObject().value("code").toString());
    return values;
}
}

class PointTableImportTests final : public QObject
{
    Q_OBJECT
private slots:
    void inspectKeepsDuplicateHeaderIndicesAndAtMostFiveSamples();
    void inspectionIsBoundedWhileBuildValidatesTheWholeFile();
    void utf8IsStrictAndBomOnlyIsNotAHeader();
    void csvSyntaxAndFieldColumnByteLimitsAreEnforced();
    void csvAndTsvAppendBothTypesWithQuotedUnicodeAndUnknownFieldsPreserved();
    void channelAndMappingReferencesMustBeValid();
    void conflictsIncludeDisabledBindingsAndImportedRows();
    void invalidRowsCollectAllFieldErrorsAndNeverReturnPartialProject();
    void errorReportIsBoundedButCountsAllInvalidRows();
    void tenThousandRecordBoundaryAndByteProgressAreReal();
    void cancellationBeforeOrDuringParsingNeverReturnsAProject();
};

void PointTableImportTests::inspectKeepsDuplicateHeaderIndicesAndAtMostFiveSamples()
{
    QByteArray bytes = QByteArray::fromHex("efbbbf") + "same,same,type,inputIoa,outputIoa\r\n";
    for (int i = 0; i < 8; ++i) bytes += record({QString::number(i), QStringLiteral("名称,带逗号"), "1", QString::number(i), QString::number(i)});
    const auto result = Import::inspect(bytes);
    QVERIFY2(result.valid, qPrintable(result.message));
    QCOMPARE(result.headers.size(), 5); QCOMPARE(result.sampleRows.size(), 5);
    QCOMPARE(result.headers.at(0).toObject().value("name").toString(), QStringLiteral("same"));
    QCOMPARE(result.headers.at(1).toObject().value("name").toString(), QStringLiteral("same"));
    QCOMPARE(result.headers.at(1).toObject().value("index").toInt(), 1);
    QCOMPARE(result.sampleRows.first().toObject().value("row").toInt(), 2);
    QCOMPARE(result.sampleRows.first().toObject().value("cells").toArray().at(1).toString(), QStringLiteral("名称,带逗号"));
}

void PointTableImportTests::inspectionIsBoundedWhileBuildValidatesTheWholeFile()
{
    auto input = request("id,name,type,inputIoa,outputIoa\n");
    for (int i = 0; i < 5; ++i) input.content += record({QStringLiteral("p%1").arg(i), "Point", "1", QString::number(i), QString::number(i)});
    input.content += "\"unterminated";
    QVERIFY(Import::inspect(input.content).valid);
    const auto result = Import::build(input);
    QVERIFY(!result.valid); QVERIFY(result.project.isEmpty());
    QCOMPARE(result.code, QStringLiteral("CSV_QUOTE_UNCLOSED"));
    QCOMPARE(result.validRows, 5); QCOMPARE(result.invalidRows, 1); QCOMPARE(result.rowCount, 6);
    QCOMPARE(result.errors.first().toObject().value("row").toInt(), 7);
}

void PointTableImportTests::utf8IsStrictAndBomOnlyIsNotAHeader()
{
    for (const auto &invalid : {QByteArray::fromHex("c0af"), QByteArray::fromHex("e282"), QByteArray::fromHex("eda080"), QByteArray::fromHex("ff")}) {
        auto input = request(); input.content += invalid;
        QCOMPARE(Import::inspect(input.content).code, QStringLiteral("INVALID_UTF8"));
        const auto result = Import::build(input);
        QCOMPARE(result.code, QStringLiteral("INVALID_UTF8")); QVERIFY(result.project.isEmpty());
    }
    QCOMPARE(Import::inspect(QByteArray::fromHex("efbbbf")).code, QStringLiteral("CSV_EMPTY"));
}

void PointTableImportTests::csvSyntaxAndFieldColumnByteLimitsAreEnforced()
{
    for (const auto &invalid : {QByteArray("a\"b,c\n"), QByteArray("\"a\"x,c\n")})
        QCOMPARE(Import::inspect(invalid).code, QStringLiteral("CSV_QUOTE_INVALID"));
    QCOMPARE(Import::inspect("\"a").code, QStringLiteral("CSV_QUOTE_UNCLOSED"));
    QVERIFY(Import::inspect(QByteArray(2048, 'a')).valid);
    QCOMPARE(Import::inspect(QByteArray(2049, 'a')).code, QStringLiteral("FIELD_TOO_LONG"));
    const QString emoji = QString::fromUtf8("\xf0\x9f\x94\x8c");
    QVERIFY(Import::inspect(emoji.repeated(1024).toUtf8()).valid);
    QCOMPARE(Import::inspect(emoji.repeated(1025).toUtf8()).code, QStringLiteral("FIELD_TOO_LONG"));
    QStringList columns;
    for (int i = 0; i < 64; ++i) columns.append(QStringLiteral("same"));
    QCOMPARE(Import::inspect(columns.join(QChar(',')).toUtf8()).headers.size(), 64);
    columns.append(QStringLiteral("extra"));
    auto input = request(columns.join(QChar(',')).toUtf8());
    const auto result = Import::build(input);
    QCOMPARE(result.code, QStringLiteral("COLUMN_LIMIT_EXCEEDED"));
    QCOMPARE(result.errors.first().toObject().value("column").toInt(), 64);
    QCOMPARE(Import::inspect(QByteArray(Import::MaximumBytes + 1, 'a')).code, QStringLiteral("FILE_SIZE_INVALID"));
    QCOMPARE(Import::inspect("a;b", QChar(';')).code, QStringLiteral("INVALID_DELIMITER"));
}

void PointTableImportTests::csvAndTsvAppendBothTypesWithQuotedUnicodeAndUnknownFieldsPreserved()
{
    for (const auto delimiter : {QChar(','), QChar('\t')}) {
        QByteArray bytes = QByteArray::fromHex("efbbbf") + record({"duplicate", "duplicate", "type", "input", "output", "unit", "description"}, delimiter);
        bytes += record({QStringLiteral("状态 点-α"), QStringLiteral("名称 \"带引号\",和\t制表符"), "01", "0", "16777215", "", "first\r\nsecond"}, delimiter);
        bytes += record({QStringLiteral("测量"), "Measure", "13", "16777215", "0", "kW", "measurement"}, delimiter);
        auto input = request(bytes); input.delimiter = delimiter; input.mapping.insert("unit", 5); input.mapping.insert("description", 6);
        const auto original = QJsonDocument::fromJson(input.baseProject).object();
        const auto result = Import::build(input);
        QVERIFY2(result.valid, qPrintable(result.message));
        QCOMPARE(result.rowCount, 2); QCOMPARE(result.validRows, 2); QCOMPARE(result.invalidRows, 0);
        const auto points = result.project.value("points").toArray();
        QCOMPARE(points.size(), 3); QCOMPARE(points.first(), original.value("points").toArray().first());
        const auto status = points.at(1).toObject(), measurement = points.at(2).toObject();
        QCOMPARE(status.value("id").toString(), QStringLiteral("状态 点-α"));
        QCOMPARE(status.value("kind").toInt(), 0); QCOMPARE(status.value("valueType").toInt(), 0);
        QCOMPARE(status.value("description").toString(), QStringLiteral("first\r\nsecond"));
        QCOMPARE(measurement.value("kind").toInt(), 1); QCOMPARE(measurement.value("valueType").toInt(), 2);
        QCOMPARE(measurement.value("unit").toString(), QStringLiteral("kW"));
        const auto bindings = result.project.value("bindings").toArray();
        QCOMPARE(bindings.size(), 6); QCOMPARE(bindings.at(0), original.value("bindings").toArray().at(0));
        QCOMPARE(bindings.at(2).toObject().value("id").toString(), QStringLiteral("in-状态 点-α"));
        QCOMPARE(bindings.at(2).toObject().value("address").toObject().value("ioa").toInt(), 0);
        for (auto it = original.begin(); it != original.end(); ++it)
            if (it.key() != "points" && it.key() != "bindings") QCOMPARE(result.project.value(it.key()), it.value());
        QCOMPARE(result.previewRows.at(1).toObject().value("row").toInt(), 3);
        QCOMPARE(QJsonDocument::fromJson(input.baseProject).object(), original);
    }
}

void PointTableImportTests::channelAndMappingReferencesMustBeValid()
{
    auto input = request();
    input.inputChannelId = QStringLiteral("missing"); QCOMPARE(Import::build(input).code, QStringLiteral("INPUT_CHANNEL_INVALID"));
    input = request(); input.outputChannelId = QStringLiteral("input"); QCOMPARE(Import::build(input).code, QStringLiteral("OUTPUT_CHANNEL_INVALID"));
    auto project = baseProject();
    auto channels = project.value("channels").toArray();
    auto client = channels.first().toObject(); client.insert("enabled", false); channels.replace(0, client); project.insert("channels", channels);
    input = request(); input.baseProject = QJsonDocument(project).toJson(); QCOMPARE(Import::build(input).code, QStringLiteral("INPUT_CHANNEL_INVALID"));
    input = request(); input.mapping.remove("type"); QCOMPARE(Import::build(input).code, QStringLiteral("MAPPING_INVALID"));
    input = request(); input.mapping.insert("id", 0.25); QCOMPARE(Import::build(input).code, QStringLiteral("MAPPING_INVALID"));
    input = request(); input.mapping.insert("unit", 5); QCOMPARE(Import::build(input).code, QStringLiteral("MAPPING_INVALID"));
    input = request(); input.mapping.insert("unknown", 0); QCOMPARE(Import::build(input).code, QStringLiteral("MAPPING_INVALID"));
    input = request(); input.mapping.insert("unit", QJsonValue::Null); QVERIFY(Import::build(input).valid);
    input = request(); input.mapping.insert("name", 0); QVERIFY(Import::build(input).valid);
    input = request(); input.baseProject = "[]"; QCOMPARE(Import::build(input).code, QStringLiteral("BASE_PROJECT_INVALID"));
    project = baseProject(); project.insert("schemaVersion", 5); input = request(); input.baseProject = QJsonDocument(project).toJson();
    QCOMPARE(Import::build(input).code, QStringLiteral("BASE_PROJECT_INVALID"));
}

void PointTableImportTests::conflictsIncludeDisabledBindingsAndImportedRows()
{
    auto input = request("id,name,type,inputIoa,outputIoa\na,Point,1,100000,200000\na,Again,13,100000,200000\nexisting,Old,1,2,3\n");
    auto project = baseProject();
    auto bindings = project.value("bindings").toArray();
    auto extra = bindings.first().toObject(); extra.insert("id", "in-a"); extra.insert("channelId", "opaque"); bindings.append(extra);
    project.insert("bindings", bindings); input.baseProject = QJsonDocument(project).toJson();
    const auto result = Import::build(input);
    QVERIFY(!result.valid); QVERIFY(result.project.isEmpty());
    QCOMPARE(result.rowCount, 3); QCOMPARE(result.invalidRows, 3); QCOMPARE(result.errorCount, 9);
    QCOMPARE(codes(result), QSet<QString>({"POINT_ID_CONFLICT", "BINDING_ID_CONFLICT", "INPUT_IOA_CONFLICT", "OUTPUT_IOA_CONFLICT"}));
    for (const auto &error : result.errors) QVERIFY(error.toObject().value("row").toInt() >= 2);
}

void PointTableImportTests::invalidRowsCollectAllFieldErrorsAndNeverReturnPartialProject()
{
    const auto result = Import::build(request("id,name,type,inputIoa,outputIoa\ngood,Good,1,0,1\n , ,9,-1,1.25\nshort,name,1\n"));
    QVERIFY(!result.valid); QVERIFY(result.project.isEmpty());
    QCOMPARE(result.rowCount, 3); QCOMPARE(result.validRows, 1); QCOMPARE(result.invalidRows, 2); QCOMPARE(result.errorCount, 6);
    QCOMPARE(result.previewRows.size(), 3); QVERIFY(result.previewRows.first().toObject().value("valid").toBool());
    QVERIFY(!result.previewRows.at(1).toObject().value("valid").toBool());
    QCOMPARE(codes(result), QSet<QString>({"POINT_ID_REQUIRED", "POINT_NAME_REQUIRED", "TYPE_UNSUPPORTED", "INPUT_IOA_INVALID", "OUTPUT_IOA_INVALID", "ROW_COLUMN_COUNT"}));
    QCOMPARE(result.errors.first().toObject().value("row").toInt(), 3);
    QCOMPARE(result.errors.first().toObject().value("column").toInt(), 0);
}

void PointTableImportTests::errorReportIsBoundedButCountsAllInvalidRows()
{
    auto input = request("id,name,type,inputIoa,outputIoa\n");
    for (int i = 0; i < 1100; ++i) input.content += record({QStringLiteral("p%1").arg(i), "Point", "9", QString::number(i), QString::number(i)});
    const auto result = Import::build(input);
    QVERIFY(!result.valid); QVERIFY(result.project.isEmpty()); QVERIFY(result.errorsTruncated);
    QCOMPARE(result.errorCount, 1100); QCOMPARE(result.errors.size(), 1000);
    QCOMPARE(result.invalidRows, 1100); QCOMPARE(result.rowCount, 1100); QCOMPARE(result.previewRows.size(), 1100);
}

void PointTableImportTests::tenThousandRecordBoundaryAndByteProgressAreReal()
{
    auto input = request("id,name,type,inputIoa,outputIoa\n");
    for (int i = 0; i < Import::MaximumRows; ++i) input.content += record({QStringLiteral("点%1").arg(i), "Point", "1", QString::number(i), QString::number(i)});
    qint64 lastBytes = -1; int lastRows = -1; bool monotonic = true;
    const auto result = Import::build(input, {[&](qint64 bytes, int rows) {monotonic = monotonic && bytes >= lastBytes && rows >= lastRows; lastBytes = bytes; lastRows = rows;}, {}});
    QVERIFY2(result.valid, qPrintable(result.message)); QVERIFY(monotonic);
    QCOMPARE(result.rowCount, 10000); QCOMPARE(result.project.value("points").toArray().size(), 10001);
    QCOMPARE(lastBytes, input.content.size()); QCOMPARE(lastRows, 10000);
    input.content += record({"one-too-many", "Point", "1", "10000", "10000"});
    const auto oversized = Import::build(input);
    QVERIFY(!oversized.valid); QVERIFY(oversized.project.isEmpty());
    QCOMPARE(oversized.code, QStringLiteral("ROW_LIMIT_EXCEEDED")); QCOMPARE(oversized.rowCount, 10001);
}

void PointTableImportTests::cancellationBeforeOrDuringParsingNeverReturnsAProject()
{
    auto input = request("id,name,type,inputIoa,outputIoa\na,A,1,0,1\nb,B,1,2,3\nc,C,1,4,5\n");
    const auto immediate = Import::build(input, {{}, [] {return true;}});
    QVERIFY(immediate.cancelled); QVERIFY(!immediate.valid); QVERIFY(immediate.project.isEmpty()); QCOMPARE(immediate.errorCount, 0);
    bool cancelled = false;
    const auto during = Import::build(input, {[&](qint64, int rows) {if (rows >= 2) cancelled = true;}, [&] {return cancelled;}});
    QVERIFY(during.cancelled); QVERIFY(!during.valid); QVERIFY(during.project.isEmpty());
    QCOMPARE(during.rowCount, 2); QCOMPARE(during.validRows, 2);
    QVERIFY(Import::inspect(input.content, QChar(','), [] {return true;}).cancelled);
}

QTEST_GUILESS_MAIN(PointTableImportTests)
#include "pointtableimport_tests.moc"
