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
    void incrementalEvaluationKeepsUnrelatedResultsAndExpiresTransitiveLimits() {
        auto config=configuration();
        auto separate=config.definitions[0];separate.pointId="separate";
        separate.inputs.removeFirst();separate.expression=ref("temperature-b");
        config.definitions.append(separate);
        auto outer=separate;outer.pointId="outer";
        outer.inputs={{"mean","",CalculationValueType::Float64,"C",200}};
        outer.expression=ref("mean");config.definitions.append(outer);
        auto downstream=outer;downstream.pointId="downstream";
        downstream.inputs={{"outer","",CalculationValueType::Float64,"C",1000}};
        downstream.expression=ref("outer");config.definitions.append(downstream);
        const auto plan=Calculations::prepare(config);QVERIFY(plan);
        auto samples=observations();
        auto results=Calculations::evaluate(*plan,samples,200,{1,0});
        QVERIFY(results["downstream"].succeeded());
        QSet<QString> evaluated;
        // No source or deadline changed: even calculatedAt stays untouched.
        results=Calculations::evaluateIncremental(*plan,samples,250,{2,0},results,{},&evaluated);
        QVERIFY(evaluated.isEmpty());
        for(const auto &result:results)QCOMPARE(result.calculatedAt.seconds,qint64(1));
        samples["temperature-a"].value=30.5;
        results=Calculations::evaluateIncremental(*plan,samples,260,{3,0},results,{{"node-a","temperature-a"}},&evaluated);
        QCOMPARE(evaluated,QSet<QString>({"mean","outer","downstream"}));
        QCOMPARE(results["separate"].calculatedAt.seconds,qint64(1));
        QCOMPARE(results["mean"].calculatedAt.seconds,qint64(3));
        QCOMPARE(std::get<double>(*results["downstream"].value),29.0);
        // A tighter age bound on an intermediate calculation propagates to
        // its consumers even when their own direct age bound is more lenient.
        results=Calculations::evaluateIncremental(*plan,samples,301,{4,0},results,{},&evaluated);
        QCOMPARE(evaluated,QSet<QString>({"outer","downstream"}));
        QVERIFY(results["mean"].succeeded());QVERIFY(results["separate"].succeeded());
        QCOMPARE(results["mean"].calculatedAt.seconds,qint64(3));
        QCOMPARE(results["outer"].errorCode,QString("CALCULATION_INPUT_EXPIRED"));
        QCOMPARE(results["downstream"].errorCode,QString("CALCULATION_DEPENDENCY_INVALID"));
        QCOMPARE(results["downstream"].calculatedAt.seconds,qint64(4));
        samples["temperature-a"].observedMonotonicMillis=350;
        samples["temperature-b"].observedMonotonicMillis=350;
        results=Calculations::evaluateIncremental(*plan,samples,350,{5,0},results,
            {{"node-a","temperature-a"},{"node-b","temperature-b"}});
        for(const auto &result:results)QVERIFY(result.succeeded());
    }
    void capacityPreparedGraphAndImmutableGeneration() {
        auto config=configuration();const auto prototype=config.definitions.first();config.definitions.clear();
        for(int i=0;i<Calculations::MaximumDefinitions;++i){auto d=prototype;d.pointId=QStringLiteral("result-%1").arg(i);config.definitions.append(d);}
        QString error;const auto plan=Calculations::prepare(config,&error);QVERIFY2(plan,qPrintable(error));
        const auto encoded=Calculations::encode(config);QVERIFY(!encoded.isEmpty());
        CalculationConfiguration decoded;QVERIFY(Calculations::decode(encoded,&decoded));
        const auto values=Calculations::evaluate(*plan,observations(),200,{100,5});
        QCOMPARE(values.size(),Calculations::MaximumDefinitions);
        for(const auto &d:config.definitions){QVERIFY(values[d.pointId].succeeded());QCOMPARE(std::get<double>(*values[d.pointId].value),27.0);}
        config.definitions[0].expression=ref("temperature-a");
        QCOMPARE(std::get<double>(*Calculations::evaluate(*plan,observations(),200,{100,5})["result-0"].value),27.0);
        config=decoded;auto extra=prototype;extra.pointId="overflow";config.definitions.append(extra);
        QVERIFY(!Calculations::prepare(config));QVERIFY(Calculations::encode(config).isEmpty());
        const auto expired=Calculations::evaluate(*plan,observations(),1200,{101,0});
        QCOMPARE(expired.size(),Calculations::MaximumDefinitions);
        for(const auto &r:expired)QCOMPARE(r.errorCode,QString("CALCULATION_INPUT_EXPIRED"));
    }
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
