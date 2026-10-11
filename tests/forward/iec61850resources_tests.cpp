#include "application/iec61850resources.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QtTest>

using PowerCommForwarder::Iec61850Resources;

namespace {
QByteArray model() {
    return R"(<SCL xmlns="http://www.iec.ch/61850/2003/SCL"><IED name="IED1"><AccessPoint name="S1"><Server><LDevice inst="LD0" ldName="FUNCTIONAL_LD"><LN0 lnClass="LLN0" lnType="L"><DataSet name="ds"><FCDA ldInst="LD0" lnClass="LLN0" doName="Ind" daName="stVal" fc="ST"/></DataSet><ReportControl name="brcb" rptID="R1" buffered="true" datSet="ds" confRev="1"><OptFields dataSet="true" dataRef="true" configRef="true"/></ReportControl></LN0></LDevice></Server></AccessPoint></IED><DataTypeTemplates><LNodeType id="L" lnClass="LLN0"><DO name="Ind" type="D"/></LNodeType><DOType id="D" cdc="SPS"><DA name="stVal" bType="BOOLEAN" fc="ST"/><DA name="q" bType="Quality" fc="ST"/><DA name="t" bType="Timestamp" fc="ST"/></DOType></DataTypeTemplates></SCL>)";
}
QJsonObject request(const QByteArray &bytes, const QString &name = "device.scd") {
    return {{"fileName", name}, {"contentBase64", QString::fromLatin1(bytes.toBase64())}};
}
QJsonObject resource(const QByteArray &bytes, const QString &name = "device.scd") {
    const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    auto result = request(bytes, name); result.insert("id", sha); result.insert("sha256", sha); return result;
}
QString code(const PowerComm::App::AppError &error) { return error.context.value("code").toString(); }
QByteArray withTemplates(const QByteArray &templates, const QByteArray &node = "<LN0 lnClass=\"LLN0\" lnType=\"L\"/>") {
    return "<SCL><IED name=\"IED1\"><AccessPoint name=\"S1\"><Server><LDevice inst=\"LD0\">" + node
        + "</LDevice></Server></AccessPoint></IED><DataTypeTemplates>" + templates + "</DataTypeTemplates></SCL>";
}
QByteArray chain(int length, bool branches, const QByteArray &tag = "BDA", const QByteArray &memberName = "member") {
    QByteArray types("<LNodeType id=\"L\"><DO name=\"Ind\" type=\"D\"/></LNodeType><DOType id=\"D\" cdc=\"SPS\"><DA name=\"root\" bType=\"Struct\" type=\"T0\" fc=\"ST\"/></DOType>");
    for (int i = 0; i < length; ++i) {
        types += "<DAType id=\"T" + QByteArray::number(i) + "\">";
        for (int j = 0; j < (branches ? 2 : 1); ++j) {
            types += "<" + tag + " name=\"" + memberName + QByteArray::number(j) + "\" bType=\"";
            if (i + 1 < length) types += "Struct\" type=\"T" + QByteArray::number(i + 1);
            else types += "BOOLEAN";
            types += "\"/>";
        }
        types += "</DAType>";
    }
    return withTemplates(types);
}
}

class Iec61850ResourcesTests : public QObject {
    Q_OBJECT
private slots:
    void exactOriginalBytesAndCatalogAreReturned() {
        const auto bytes = model();
        const auto inspected = Iec61850Resources::inspect(request(bytes, "保护.ICD"));
        QVERIFY2(inspected, qPrintable(inspected ? QString{} : inspected.error().message));
        QCOMPARE(inspected.value().value("resource").toObject(), resource(bytes, "保护.ICD"));
        QCOMPARE(inspected.value().value("bytes").toInt(), bytes.size());
        const auto catalog = inspected.value().value("catalog").toObject();
        QVERIFY(!catalog.value("truncated").toBool());
        const auto points = catalog.value("points").toArray(); QCOMPARE(points.size(), 1);
        const auto point = points.first().toObject();
        QCOMPARE(point.value("domain").toString(), QString("FUNCTIONAL_LD"));
        QCOMPARE(point.value("valueReference").toString(), QString("LLN0$ST$Ind$stVal"));
        QCOMPARE(point.value("qualityReference").toString(), QString("LLN0$ST$Ind$q"));
        QCOMPARE(point.value("timestampReference").toString(), QString("LLN0$ST$Ind$t"));
        QCOMPARE(point.value("kind").toInt(), 0); QCOMPARE(point.value("valueType").toInt(), 0);
        const auto report = catalog.value("reports").toArray().first().toObject();
        QCOMPARE(report.value("accessPoint").toString(), QString("S1"));
        QCOMPARE(report.value("domain").toString(), QString("FUNCTIONAL_LD"));
        QCOMPARE(report.value("reportControlReference").toString(), QString("LLN0$BR$brcb"));
        QCOMPARE(report.value("dataset").toString(), QString("LLN0$ds"));
    }
    void snapshotsHavePrivatePermissionsAndSharedLifetime() {
        QString path, directory;
        std::shared_ptr<QTemporaryDir> owner;
        {
            const auto resolved = Iec61850Resources::resolve({{"iec61850Resources", QJsonArray{resource(model())}}});
            QVERIFY2(resolved, qPrintable(resolved ? QString{} : resolved.error().message));
            QCOMPARE(resolved.value().resources.resources.size(), 1);
            const auto snapshot = resolved.value().resources.resources.first();
            path = snapshot.snapshotPath; directory = resolved.value().directory->path(); owner = resolved.value().directory;
            QVERIFY(QFileInfo(path).fileName().endsWith(".scd"));
            QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), model());
            QCOMPARE(snapshot.sha256, QCryptographicHash::hash(model(), QCryptographicHash::Sha256));
            QCOMPARE(snapshot.size, model().size());
            const auto forbidden = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
                | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
            QVERIFY(!(QFileInfo(path).permissions() & forbidden));
            QVERIFY(!(QFileInfo(directory).permissions() & forbidden));
        }
        QVERIFY(QFile::exists(path)); owner.reset(); QVERIFY(!QFile::exists(path)); QVERIFY(!QFile::exists(directory));
        const auto absent = Iec61850Resources::resolve({}); QVERIFY(absent); QVERIFY(!absent.value().directory);
    }
    void requestShapePathsAndCanonicalBase64AreStrict() {
        auto body = request(model()); body.insert("path", "/tmp/arbitrary.scd");
        const auto extra = Iec61850Resources::inspect(body); QVERIFY(!extra); QCOMPARE(code(extra.error()), QString("INVALID_REQUEST"));
        for (const auto &name : {"../x.scd", "sub/x.scd", "sub\\x.scd", "x.xml"}) QVERIFY(!Iec61850Resources::inspect(request(model(), name)));
        for (const auto &encoded : {"", "QQ", "QQ==\n", "QR==", "AA-_", "===="}) {
            const auto invalid = Iec61850Resources::inspect({{"fileName", "x.scd"}, {"contentBase64", encoded}});
            QVERIFY(!invalid); QCOMPARE(code(invalid.error()), QString("INVALID_BASE64"));
        }
        const auto oversized = Iec61850Resources::inspect(request(QByteArray(Iec61850Resources::MaximumResourceBytes + 1, ' ')));
        QVERIFY(!oversized); QCOMPARE(oversized.error().context.value("status").toInt(), 413);
    }
    void everyBundledResourceIsValidatedAndDigestIsRequired() {
        auto entry = resource(model()); entry.insert("sha256", QString(64, '0'));
        QVERIFY(!Iec61850Resources::resolve({{"iec61850Resources", QJsonArray{entry}}}));
        entry = resource(model()); entry.insert("contentBase64", QString::fromLatin1((model() + " ").toBase64()));
        const auto mismatch = Iec61850Resources::resolve({{"iec61850Resources", QJsonArray{entry}}});
        QVERIFY(!mismatch); QCOMPARE(code(mismatch.error()), QString("RESOURCE_DIGEST_MISMATCH"));
        QVERIFY(!Iec61850Resources::resolve({{"iec61850Resources", QJsonArray{resource(model()), resource(model())}}}));
        const auto unusedInvalid = Iec61850Resources::resolve({{"channels", QJsonArray{}}, {"iec61850Resources", QJsonArray{resource("<SCL/>")}}});
        QVERIFY(!unusedInvalid); QCOMPARE(code(unusedInvalid.error()), QString("INVALID_SCL"));
    }
    void unsafeXmlAndExpandedTemplateCyclesAreRejectedBeforeParsing() {
        const auto unsafe = Iec61850Resources::inspect(request("<!DOCTYPE SCL [<!ENTITY a 'unsafe'>]>" + model()));
        QVERIFY(!unsafe); QCOMPARE(code(unsafe.error()), QString("SCL_UNSAFE_XML"));
        auto cycle = model(); cycle.replace("<DA name=\"stVal\" bType=\"BOOLEAN\" fc=\"ST\"/>", "<SDO name=\"again\" type=\"D\"/>");
        const auto recursive = Iec61850Resources::inspect(request(cycle));
        QVERIFY(!recursive); QCOMPARE(code(recursive.error()), QString("SCL_TEMPLATE_CYCLE"));
        QByteArray deep("<SCL>"); for (int i = 0; i < 64; ++i) deep += "<Private>";
        for (int i = 0; i < 64; ++i) deep += "</Private>"; deep += "</SCL>";
        const auto depth = Iec61850Resources::inspect(request(deep)); QVERIFY(!depth); QCOMPARE(code(depth.error()), QString("SCL_XML_LIMIT"));
    }
    void cacheCannotBypassDepthAndBothDaAndBdaExpansionAreBounded() {
        const auto deep = Iec61850Resources::inspect(request(chain(40, false)));
        QVERIFY(!deep); QCOMPARE(code(deep.error()), QString("SCL_MODEL_LIMIT"));
        for (const auto &tag : {QByteArray("DA"), QByteArray("BDA")}) {
            const auto exponential = Iec61850Resources::inspect(request(chain(14, true, tag)));
            QVERIFY(!exponential); QCOMPARE(code(exponential.error()), QString("SCL_MODEL_LIMIT"));
        }
        auto cycle = chain(2, false); cycle.replace("bType=\"BOOLEAN\"", "bType=\"Struct\" type=\"T0\"");
        const auto recursive = Iec61850Resources::inspect(request(cycle));
        QVERIFY(!recursive); QCOMPARE(code(recursive.error()), QString("SCL_TEMPLATE_CYCLE"));
        const auto strings = Iec61850Resources::inspect(request(chain(11, true, "BDA", QByteArray(1024, 'n'))));
        QVERIFY(!strings); QCOMPARE(code(strings.error()), QString("SCL_MODEL_LIMIT"));
        QByteArray instances;
        for (int i = 0; i < 1000; ++i) instances += "<LN lnClass=\"GGIO\" inst=\"" + QByteArray::number(i) + "\" lnType=\"L\"/>";
        const QByteArray longValue = "<LNodeType id=\"L\"><DO name=\"Ind\" type=\"D\"/></LNodeType><DOType id=\"D\"><DA name=\"stVal\" bType=\"BOOLEAN\" fc=\"ST\"><Val>" + QByteArray(4096, 'x') + "</Val></DA></DOType>";
        const auto copiedSubtree = Iec61850Resources::inspect(request(withTemplates(longValue, instances)));
        QVERIFY(!copiedSubtree); QCOMPARE(code(copiedSubtree.error()), QString("SCL_MODEL_LIMIT"));
    }
    void allInstancesAreBudgetedAndNamespaceAttributesCannotShadowReferences() {
        QByteArray templates("<LNodeType id=\"L\"><DO name=\"Ind\" type=\"D\"/></LNodeType><DOType id=\"D\" cdc=\"SPS\">");
        for (int i = 0; i < 100; ++i) templates += "<DA name=\"v" + QByteArray::number(i) + "\" bType=\"BOOLEAN\" fc=\"ST\"/>";
        templates += "</DOType>";
        QByteArray instances;
        for (int i = 0; i < 101; ++i) instances += "<LN lnClass=\"GGIO\" inst=\"" + QByteArray::number(i) + "\" lnType=\"L\"/>";
        const auto repeated = Iec61850Resources::inspect(request(withTemplates(templates, instances)));
        QVERIFY(!repeated); QCOMPARE(code(repeated.error()), QString("SCL_MODEL_LIMIT"));
        auto shadowed = chain(14, true);
        shadowed.replace("<DO name=\"Ind\" type=\"D\"/>", "<DO xmlns:x=\"urn:vendor\" name=\"Ind\" type=\"D\" x:type=\"Empty\"/>");
        shadowed.replace("</DataTypeTemplates>", "<DOType id=\"Empty\"/></DataTypeTemplates>");
        const auto rejected = Iec61850Resources::inspect(request(shadowed));
        QVERIFY(!rejected); QCOMPARE(code(rejected.error()), QString("SCL_MODEL_LIMIT"));
    }
    void xmlNodesFieldsAndMissingTemplatesAreBounded() {
        QByteArray many("<SCL>"); for (int i = 0; i < 100000; ++i) many += "<P/>"; many += "</SCL>";
        const auto nodes = Iec61850Resources::inspect(request(many)); QVERIFY(!nodes); QCOMPARE(code(nodes.error()), QString("SCL_XML_LIMIT"));
        auto field = model(); field.replace("name=\"IED1\"", "name=\"" + QByteArray(2049, 'n') + "\"");
        const auto large = Iec61850Resources::inspect(request(field)); QVERIFY(!large); QCOMPARE(code(large.error()), QString("SCL_FIELD_LIMIT"));
        auto missing = model(); missing.replace("type=\"D\"", "type=\"missing\"");
        const auto unresolved = Iec61850Resources::inspect(request(missing)); QVERIFY(!unresolved); QCOMPARE(code(unresolved.error()), QString("SCL_TEMPLATE_MISSING"));
        auto duplicate = model(); duplicate.replace("</DataTypeTemplates>", "<DOType id=\"D\"/></DataTypeTemplates>");
        const auto repeated = Iec61850Resources::inspect(request(duplicate)); QVERIFY(!repeated); QCOMPARE(code(repeated.error()), QString("SCL_TEMPLATE_INVALID"));
    }
    void arraysAreExplicitlyUnsupportedAndOverflowIsRejectedFirst() {
        for (const auto &count : {"1", "2", "100000"}) {
            auto array = model(); array.replace("name=\"stVal\"", QByteArray("count=\"") + count + "\" name=\"stVal\"");
            const auto rejected = Iec61850Resources::inspect(request(array)); QVERIFY(!rejected); QCOMPARE(code(rejected.error()), QString("SCL_UNSUPPORTED_ARRAY"));
        }
        for (const auto &count : {"0", "-1", "100001", "184467440737095516160000"}) {
            auto array = model(); array.replace("name=\"stVal\"", QByteArray("count=\"") + count + "\" name=\"stVal\"");
            const auto rejected = Iec61850Resources::inspect(request(array)); QVERIFY(!rejected); QCOMPARE(code(rejected.error()), QString("SCL_MODEL_LIMIT"));
        }
        auto unused = model(); unused.replace("</DataTypeTemplates>", "<DAType id=\"unused\"><BDA name=\"array\" bType=\"BOOLEAN\" count=\"1\"/></DAType></DataTypeTemplates>");
        const auto rejected = Iec61850Resources::inspect(request(unused)); QVERIFY(!rejected); QCOMPARE(code(rejected.error()), QString("SCL_UNSUPPORTED_ARRAY"));
    }
    void bundleQuotasAndOriginalSizeBoundariesAreEnforced() {
        QJsonArray tooMany;
        for (int i = 0; i < 5; ++i) tooMany.append(resource(model() + QByteArray(i, ' ')));
        const auto count = Iec61850Resources::resolve({{"iec61850Resources", tooMany}}); QVERIFY(!count); QCOMPARE(code(count.error()), QString("RESOURCE_BUNDLE_TOO_LARGE"));
        QByteArray first = model(); first.append(QByteArray(Iec61850Resources::MaximumResourceBytes - first.size(), ' '));
        const auto exact = Iec61850Resources::inspect(request(first)); QVERIFY2(exact, qPrintable(exact ? QString{} : exact.error().message));
        auto second = first; second[second.size() - 1] = '\n';
        const auto aggregate = Iec61850Resources::resolve({{"iec61850Resources", QJsonArray{resource(first), resource(second), resource(model())}}});
        QVERIFY(!aggregate); QCOMPARE(code(aggregate.error()), QString("RESOURCE_BUNDLE_TOO_LARGE"));
    }
    void catalogUsesOnlyCompatibleScalarKindsAndScopedCompanions() {
        auto mixed = model();
        mixed.replace("<DA name=\"stVal\" bType=\"BOOLEAN\" fc=\"ST\"/>", "<DA name=\"stVal\" bType=\"BOOLEAN\" fc=\"ST\"/><DA name=\"counter\" bType=\"INT32\" fc=\"ST\"/><DA name=\"realST\" bType=\"FLOAT32\" fc=\"ST\"/><DA name=\"mag\" bType=\"Struct\" type=\"Mag\" fc=\"MX\"/><DA name=\"enum\" bType=\"Enum\" fc=\"ST\"/><DA name=\"float64\" bType=\"FLOAT64\" fc=\"MX\"/>");
        mixed.replace("</DataTypeTemplates>", "<DAType id=\"Mag\"><BDA name=\"f\" bType=\"FLOAT32\"/><BDA name=\"q\" bType=\"Quality\"/><BDA name=\"t\" bType=\"Timestamp\"/></DAType></DataTypeTemplates>");
        const auto inspected = Iec61850Resources::inspect(request(mixed)); QVERIFY2(inspected, qPrintable(inspected ? QString{} : inspected.error().message));
        const auto catalog = inspected.value().value("catalog").toObject();
        QCOMPARE(catalog.value("totals").toObject().value("points").toInt(), 4);
        QCOMPARE(catalog.value("totals").toObject().value("unsupported").toInt(), 2);
        const auto points = catalog.value("points").toArray();
        QCOMPARE(points.at(1).toObject().value("kind").toInt(), 0); QCOMPARE(points.at(1).toObject().value("valueType").toInt(), 1);
        QCOMPARE(points.at(2).toObject().value("kind").toInt(), 1); QCOMPARE(points.at(2).toObject().value("valueType").toInt(), 2);
        const auto nested = points.at(3).toObject();
        QCOMPARE(nested.value("valueReference").toString(), QString("LLN0$MX$Ind$mag$f"));
        QCOMPARE(nested.value("qualityReference").toString(), QString("LLN0$MX$Ind$mag$q"));
        QCOMPARE(nested.value("timestampReference").toString(), QString("LLN0$MX$Ind$mag$t"));
    }
    void catalogTruncationRetainsFullCounts() {
        QByteArray templates("<LNodeType id=\"L\"><DO name=\"Ind\" type=\"D\"/></LNodeType><DOType id=\"D\" cdc=\"SPS\">");
        for (int i = 0; i < 1001; ++i) templates += "<DA name=\"v" + QByteArray::number(i) + "\" bType=\"BOOLEAN\" fc=\"ST\"/>";
        templates += "</DOType>";
        const auto inspected = Iec61850Resources::inspect(request(withTemplates(templates))); QVERIFY2(inspected, qPrintable(inspected ? QString{} : inspected.error().message));
        const auto catalog = inspected.value().value("catalog").toObject();
        QCOMPARE(catalog.value("points").toArray().size(), 1000); QVERIFY(catalog.value("truncated").toBool());
        QCOMPARE(catalog.value("totals").toObject().value("points").toInt(), 1001);
    }
    void identicalReportNamesRetainTheirAccessPointAndLogicalDomain() {
        auto bytes = model();
        const auto apStart = bytes.indexOf("<AccessPoint");
        const auto apEnd = bytes.indexOf("</AccessPoint>") + qsizetype(QByteArray("</AccessPoint>").size());
        auto second = bytes.mid(apStart, apEnd - apStart);
        second.replace("name=\"S1\"", "name=\"S2\""); second.replace("ldName=\"FUNCTIONAL_LD\"", "ldName=\"SECOND_LD\"");
        bytes.replace("</IED>", second + "</IED>");
        const auto inspected = Iec61850Resources::inspect(request(bytes)); QVERIFY2(inspected, qPrintable(inspected ? QString{} : inspected.error().message));
        const auto reports = inspected.value().value("catalog").toObject().value("reports").toArray(); QCOMPARE(reports.size(), 2);
        QCOMPARE(reports.first().toObject().value("accessPoint").toString(), QString("S1"));
        QCOMPARE(reports.first().toObject().value("domain").toString(), QString("FUNCTIONAL_LD"));
        QCOMPARE(reports.last().toObject().value("accessPoint").toString(), QString("S2"));
        QCOMPARE(reports.last().toObject().value("domain").toString(), QString("SECOND_LD"));
    }
};
QTEST_GUILESS_MAIN(Iec61850ResourcesTests)
#include "iec61850resources_tests.moc"
