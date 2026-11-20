#include "powercommscada/realtime/PointDependencyIndex.h"
#include <QTest>

using namespace powercommscada::realtime;

class PointDependencyIndexTest : public QObject {
    Q_OBJECT
private slots:
    void tenThousandConsumersUseOnlyTheRequestedReverseClosure()
    {
        QVector<PointDependencyConsumer> graph;
        for(int i=0;i<10000;++i)
            graph.append({QStringLiteral("rule-%1").arg(i),{{"node",QStringLiteral("point-%1").arg(i%1100)}},{}});
        const auto index=PointDependencyIndex::build("project","revision",graph,{10000,10000,1,10000,1});
        QVERIFY(index);
        const auto affected=index->affected({{"node","point-0"}});
        QCOMPARE(affected.size(),10);
        for(int i=0;i<10000;i+=1100)QVERIFY(affected.contains(QStringLiteral("rule-%1").arg(i)));
        graph.append({"extra",{{"node","point-0"}}, {}});
        QVERIFY(!PointDependencyIndex::build("project","revision",graph,{10000,10000,1,10000,1}));
        QCOMPARE(index->affected({{"node","point-0"}}),affected);
    }
    void sharedInputsAndTransitiveDependenciesStayNodeQualified()
    {
        QVector<PointDependencyConsumer> graph{
            {"a", {{"node-a", "point"}}, {}},
            {"b", {{"node-b", "point"}}, {}},
            {"sum", {}, {"a", "b"}},
            {"alarm", {{"node-a", "point"}}, {"sum", "a"}},
            {"independent", {{"node-c", "point"}}, {}}
        };
        QString error;
        const auto index = PointDependencyIndex::build("project", "revision", graph, {5, 10, 2, 10, 3}, &error);
        QVERIFY2(index.has_value(), qPrintable(error));
        QCOMPARE(index->sources(u"alarm").size(), 2);
        QCOMPARE(index->affected({{"node-a", "point"}}), QSet<QString>({"a", "sum", "alarm"}));
        QCOMPARE(index->affected({{"node-b", "point"}}), QSet<QString>({"b", "sum", "alarm"}));
        QVERIFY(index->affected({{"unknown", "point"}}).isEmpty());
        graph[0].sources[0].pointId = "changed";
        QCOMPARE(index->sources(u"a"), QSet<PointDependencySource>({{"node-a", "point"}}));
        QCOMPARE(index->projectId(), QString("project"));
        QCOMPARE(index->revisionId(), QString("revision"));
    }
    void invalidGraphsAndEveryBudgetAreAtomic()
    {
        const PointDependencyIndex::Limits limits{4, 8, 2, 5, 3};
        const auto rejected = [&](QVector<PointDependencyConsumer> graph, PointDependencyIndex::Limits budget, const char *code) {
            QString error;
            QVERIFY(!PointDependencyIndex::build("project", "revision", graph, budget, &error));
            QCOMPARE(error, QString::fromLatin1(code));
        };
        rejected({{"a", {}, {"missing"}}}, limits, "DEPENDENCY_REFERENCE_MISSING");
        rejected({{"a", {}, {"b"}}, {"b", {}, {"a"}}}, limits, "DEPENDENCY_CYCLE");
        rejected({{"a", {}, {}}, {"a", {}, {}}}, limits, "DEPENDENCY_CONSUMER_INVALID");
        rejected({{"a", {{"bad/node", "point"}}, {}}}, limits, "DEPENDENCY_SOURCE_INVALID");
        rejected({{"a", {{"n", "a"}, {"n", "b"}, {"n", "c"}}, {}}}, limits, "DEPENDENCY_CLOSURE_LIMIT");
        rejected({{"a", {{"n", "a"}}, {}}, {"b", {}, {"a"}}}, {1, 8, 2, 5, 3}, "DEPENDENCY_INDEX_LIMIT");
        rejected({{"a", {{"n", "a"}}, {}}, {"b", {}, {"a"}}}, {4, 1, 2, 5, 3}, "DEPENDENCY_INDEX_LIMIT");
        rejected({{"a", {{"n", "a"}}, {}}, {"b", {}, {"a"}}}, {4, 8, 2, 1, 3}, "DEPENDENCY_INDEX_LIMIT");
        // a and b are memoized before c: cached closures must not bypass depth.
        rejected({{"a", {{"n", "a"}}, {}}, {"b", {}, {"a"}}, {"c", {}, {"b"}}},
                 {4, 8, 2, 5, 2}, "DEPENDENCY_DEPTH_LIMIT");
    }
};

QTEST_GUILESS_MAIN(PointDependencyIndexTest)
#include "test_point_dependency_index.moc"
