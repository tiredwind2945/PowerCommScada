#include "powercommscada/rules/Calculation.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <limits>
using namespace powercommscada;
using namespace rules;
namespace {
QJsonObject ref(const char *id) { return {{"op", "ref"}, {"pointId", id}}; }
QJsonObject expression(const char *op, std::initializer_list<QJsonObject> args) {
    QJsonArray array; for (const auto &arg : args) array.append(arg);
    return {{"op", op}, {"args", array}};
}
CalculationConfiguration configuration() {
    CalculationDefinition mean;
    mean.pointId="mean"; mean.valueType=CalculationValueType::Float64; mean.unit="C"; mean.maxSkewMillis=100;
    mean.inputs={{"temperature-a","node-a",CalculationValueType::Float64,"C",1000},
                 {"temperature-b","node-b",CalculationValueType::Float64,"C",1000}};
    mean.expression=expression("divide",{expression("add",{ref("temperature-a"),ref("temperature-b")}),
        QJsonObject{{"op","constant"},{"valueType","float64"},{"value",2.0}}});
    return {"project","revision",{mean}};
}
QHash<QString,CalculationObservation> observations() {
    realtime::Quality quality; quality.validity=realtime::Validity::Good; quality.freshness=realtime::Freshness::Fresh;
    return {{"temperature-a", {26.5,quality,"revision","node-a","stream-a",1,1,100,true}},
            {"temperature-b", {27.5,quality,"revision","node-b","stream-b",1,2,150,true}}};
}
}
class CalculationTest : public QObject {
    Q_OBJECT
private slots:
    void twoNodesAndRoundTrip() {
        auto config=configuration();QString error;QVERIFY2(Calculations::validate(config,&error),qPrintable(error));
        CalculationConfiguration decoded;QVERIFY(Calculations::decode(Calculations::encode(config),&decoded));
        QCOMPARE(Calculations::encode(decoded),Calculations::encode(config));
        auto results=Calculations::evaluate(decoded,observations(),200,{100,5});
        QVERIFY(results["mean"].succeeded());QCOMPARE(std::get<double>(*results["mean"].value),27.0);
        QCOMPARE(results["mean"].evidence.size(),2);QCOMPARE(results["mean"].definitionSha256.size(),64);
        QCOMPARE(results["mean"].calculatedAt.nanos,quint32(5));
        QCOMPARE(Calculations::dependencyClosure(config,u"mean"),QStringList({"mean","temperature-a","temperature-b"}));
    }
    void neverTurnUntrustedInputIntoGoodValue() {
        auto config=configuration();auto samples=observations();
        QCOMPARE(Calculations::evaluate(config,samples,1200,{1,0})["mean"].errorCode,QString("CALCULATION_INPUT_EXPIRED"));
        samples["temperature-a"].current=false;
        QVERIFY(!Calculations::evaluate(config,samples,200,{1,0})["mean"].succeeded());
        samples=observations();samples["temperature-b"].quality.validity=realtime::Validity::Suspect;
        QVERIFY(!Calculations::evaluate(config,samples,200,{1,0})["mean"].succeeded());
        samples=observations();samples["temperature-b"].revisionId="old";
        QVERIFY(!Calculations::evaluate(config,samples,200,{1,0})["mean"].succeeded());
        samples=observations();samples["temperature-b"].nodeId="node-a";
        QVERIFY(!Calculations::evaluate(config,samples,200,{1,0})["mean"].succeeded());
        samples=observations();samples["temperature-b"].observedMonotonicMillis=201;
        QVERIFY(!Calculations::evaluate(config,samples,200,{1,0})["mean"].succeeded());
        samples=observations();config.definitions[0].maxSkewMillis=49;
        QCOMPARE(Calculations::evaluate(config,samples,200,{1,0})["mean"].errorCode,QString("CALCULATION_INPUT_SKEW_EXCEEDED"));
    }
    void integerPrecisionAndOverflow() {
        auto config=configuration();auto &d=config.definitions[0];d.unit="";d.valueType=CalculationValueType::Int64;
        for(auto &i:d.inputs){i.valueType=CalculationValueType::Int64;i.unit="";}
        d.expression=expression("add",{ref("temperature-a"),ref("temperature-b")});
        auto samples=observations();samples["temperature-a"].value=qint64(9007199254740993LL);samples["temperature-b"].value=qint64(1);
        auto result=Calculations::evaluate(config,samples,200,{1,0})["mean"];
        QVERIFY(result.succeeded());QCOMPARE(std::get<qint64>(*result.value),qint64(9007199254740994LL));
        samples["temperature-a"].value=std::numeric_limits<qint64>::max();
        QCOMPARE(Calculations::evaluate(config,samples,200,{1,0})["mean"].errorCode,QString("CALCULATION_OVERFLOW"));
        d.expression=expression("multiply",{ref("temperature-a"),ref("temperature-b")});
        samples["temperature-a"].value=std::numeric_limits<qint64>::min();samples["temperature-b"].value=qint64(-1);
        QCOMPARE(Calculations::evaluate(config,samples,200,{1,0})["mean"].errorCode,QString("CALCULATION_OVERFLOW"));
        samples["temperature-a"].value=1.0;
        QCOMPARE(Calculations::evaluate(config,samples,200,{1,0})["mean"].errorCode,QString("CALCULATION_INPUT_TYPE_INVALID"));
    }
    void dependencyGraphAndTransitiveExpiry() {
        auto config=configuration();auto copy=config.definitions[0];copy.pointId="outer";
        copy.inputs={{"mean","",CalculationValueType::Float64,"C",60}};
        copy.expression=ref("mean");config.definitions.prepend(copy);
        QVERIFY(Calculations::validate(config));
        auto result=Calculations::evaluate(config,observations(),200,{1,0});
        QVERIFY(result["mean"].succeeded());QCOMPARE(result["outer"].errorCode,QString("CALCULATION_INPUT_EXPIRED"));
        config.definitions[1].inputs={{"outer","",CalculationValueType::Float64,"C",1000}};
        config.definitions[1].expression=ref("outer");QString error;
        QVERIFY(!Calculations::validate(config,&error));QCOMPARE(error,QString("CALCULATION_CYCLE"));
    }
    void strictSchemaUnitsAndDivision() {
        auto config=configuration();auto &d=config.definitions[0];d.inputs[1].unit="V";
        QVERIFY(!Calculations::validate(config));
        config=configuration();config.definitions[0].expression.insert("unknown",true);
        QVERIFY(!Calculations::validate(config));
        config=configuration();auto expressionNode=config.definitions[0].expression;
        auto args=expressionNode["args"].toArray();auto divisor=args[1].toObject();divisor["value"]=0.0;args[1]=divisor;
        expressionNode["args"]=args;config.definitions[0].expression=expressionNode;
        QVERIFY(Calculations::validate(config));
        QCOMPARE(Calculations::evaluate(config,observations(),200,{1,0})["mean"].errorCode,QString("CALCULATION_DIVISION_BY_ZERO"));
        auto root=QJsonDocument::fromJson(Calculations::encode(configuration())).object();root["unexpected"]=true;
        CalculationConfiguration output;QVERIFY(!Calculations::decode(QJsonDocument(root).toJson(),&output));
    }
};
QTEST_GUILESS_MAIN(CalculationTest)
#include "test_calculation.moc"
