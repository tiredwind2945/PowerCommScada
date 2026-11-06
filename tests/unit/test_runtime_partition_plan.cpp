#include <powercomm/forwardwire/RuntimePartitionPlan.h>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <algorithm>

using namespace PowerComm::ForwardWire;
namespace {
QVector<RuntimePartitionInput> inputs(int count, int channels = 1)
{
    QVector<RuntimePartitionInput> result;
    result.reserve(count);
    for (int i = 0; i < count; ++i)
        result.append({QString("p-%1").arg(i, 6, 10, QChar('0')), QString("b-%1").arg(i),
                       QString("c-%1").arg(i % channels)});
    return result;
}
auto plan(QVector<RuntimePartitionInput> values, const RuntimePartitionPlan *previous = nullptr)
{
    return buildRuntimePartitionPlan("project", previous ? "r2" : "r1", "node", 1,
                                     std::move(values), previous);
}
QHash<QString, QString> owners(const RuntimePartitionPlan &value)
{
    QHash<QString, QString> result;
    for (const auto &partition : value.partitions)
        for (const auto &point : partition.points) result.insert(point.pointId, partition.partitionId);
    return result;
}
}
class RuntimePartitionPlanTest : public QObject {
    Q_OBJECT
private slots:
    void splitsWithoutCreatingChannels()
    {
        const auto first = plan(inputs(4096)); QVERIFY(first); QCOMPARE(first->partitions.size(), 1);
        const auto split = plan(inputs(4097)); QVERIFY(split); QCOMPARE(split->partitions.size(), 2);
        QCOMPARE(split->partitions[0].channelId, split->partitions[1].channelId);
        QCOMPARE(owners(*split).size(), 4097);
    }
    void fullCapacityCanonicalAndOrderIndependent()
    {
        auto values = inputs(100000, 100);
        const auto first = plan(values); QVERIFY(first); QCOMPARE(first->partitions.size(), 100);
        const auto bytes = encodeRuntimePartitionPlan(*first);
        QVERIFY(!bytes.isEmpty()); QVERIFY(decodeRuntimePartitionPlan(bytes));
        QCOMPARE(owners(*first).size(), 100000);
        std::reverse(values.begin(), values.end());
        const auto second = plan(values); QVERIFY(second);
        QCOMPARE(runtimePartitionPlanDigest(*first), runtimePartitionPlanDigest(*second));
        QVERIFY(!plan(inputs(100001, 80)));
        QVERIFY(!plan(inputs(101, 101)));
    }
    void incrementalOwnershipAndBindingReplacement()
    {
        auto values = inputs(8200);
        const auto first = plan(values); QVERIFY(first);
        const auto before = owners(*first);
        values.remove(2, 300);
        values[0].bindingId = "replacement";
        values.append({"aaa-new", "new-binding", "c-0"});
        const auto second = plan(values, &*first); QVERIFY(second);
        const auto after = owners(*second);
        for (const auto &point : values)
            if (before.contains(point.pointId)) QCOMPARE(after.value(point.pointId), before.value(point.pointId));
        QCOMPARE(second->partitions.size(), first->partitions.size());
        QVERIFY(runtimePartitionPlanDigest(*first) != runtimePartitionPlanDigest(*second));
        auto wrong = *first; wrong.nodeId = "other"; QVERIFY(!plan(values, &wrong));
    }
    void rejectsAmbiguousAndNonCanonicalPlans()
    {
        auto values = inputs(2); values[1].bindingId = values[0].bindingId; QVERIFY(!plan(values));
        values = inputs(2); values[1].pointId = values[0].pointId; QVERIFY(!plan(values));
        const auto good = plan(inputs(3)); QVERIFY(good);
        auto bad = *good; bad.partitions[0].points[1].channelId = "wrong";
        QVERIFY(!validateRuntimePartitionPlan(bad));
        auto object = QJsonDocument::fromJson(encodeRuntimePartitionPlan(*good)).object();
        object["sourceRowVersion"] = "01";
        QVERIFY(!decodeRuntimePartitionPlan(QJsonDocument(object).toJson(QJsonDocument::Compact)));
        QVERIFY(!decodeRuntimePartitionPlan(encodeRuntimePartitionPlan(*good) + ' '));
        object["sourceRowVersion"] = "1"; object["mode"] = "history";
        QVERIFY(!decodeRuntimePartitionPlan(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    }
};
QTEST_GUILESS_MAIN(RuntimePartitionPlanTest)
#include "test_runtime_partition_plan.moc"
