#include "powercommscada/alarm/AlarmRule.h"

#include <QTest>

#include <cmath>
#include <limits>

using namespace powercommscada;

namespace {

alarm::AlarmRule rule()
{
    alarm::AlarmRule result;
    result.projectId = QStringLiteral("project-1");
    result.nodeId = QStringLiteral("node-1");
    result.ruleId = QStringLiteral("rule-1");
    result.ruleVersion = QStringLiteral("rule-version-1");
    result.configRevision = QStringLiteral("revision-1");
    result.pointId = QStringLiteral("point-1");
    result.bindingId = QStringLiteral("binding-1");
    result.channelId = QStringLiteral("channel-1");
    return result;
}

realtime::PointState point()
{
    realtime::PointState result;
    result.pointId = QStringLiteral("point-1");
    result.bindingId = QStringLiteral("binding-1");
    result.channelId = QStringLiteral("channel-1");
    result.sourceGeneration = 1;
    result.value = true;
    result.quality.validity = realtime::Validity::Good;
    result.quality.freshness = realtime::Freshness::Fresh;
    result.receivedTime = {100, 999999999};
    result.sourceTime = realtime::SourceInstant{
        {99, 123000000}, realtime::TimePrecision::Millisecond, true};
    return result;
}

} // namespace

class TestAlarmRule : public QObject
{
    Q_OBJECT
private slots:
    void comparesBooleanAndDoublePointWithoutCoercion();
    void integerThresholdsPreservePrecisionAndBoundaries();
    void preservesTypedValuesAndIntegerPrecision();
    void appliesInclusiveThresholdsAndRecoveryHysteresis();
    void equalityCannotAlternateWithZeroHysteresis();
    void rejectsHysteresisRoundedToActivationThreshold();
    void qualityRulesDetectAllAbnormalQuality();
    void rejectsInvalidRuleConfiguration();
    void rejectsMalformedPointsEvenForQualityRules();
    void fingerprintsExplicitRuleFieldsDeterministically();
};

void TestAlarmRule::integerThresholdsPreservePrecisionAndBoundaries()
{
    auto config = rule(); auto sample = point();
    config.kind = alarm::AlarmConditionKind::IntegerHigh;
    config.threshold = 9007199254740992.0;
    sample.value = qint64{9007199254740993LL};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Abnormal);
    config.kind = alarm::AlarmConditionKind::IntegerLow;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Normal);
    config.threshold = 0x1p63; sample.value = std::numeric_limits<qint64>::max();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Abnormal);
    config.kind = alarm::AlarmConditionKind::IntegerHigh;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Normal);
    config.threshold = -0x1p63; sample.value = std::numeric_limits<qint64>::min();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Abnormal);
    config.threshold = -2.5; sample.value = qint64{-2};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Abnormal);
    sample.value = qint64{-3};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Normal);
    config.threshold = 40; config.hysteresis = 2; sample.value = qint64{38};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Normal);
    sample.value = qint64{39};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Abnormal);
    config.hysteresis = 0; sample.value = qint64{40};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Abnormal);
    config.kind = alarm::AlarmConditionKind::IntegerLow; config.hysteresis = 2;
    sample.value = qint64{42};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Normal);
    sample.value = qint64{41};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true), alarm::AlarmCondition::Abnormal);
    config.threshold = 1e300; config.hysteresis = 0;
    sample.value = std::numeric_limits<qint64>::max();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Abnormal);
    config.threshold = -1e300; sample.value = std::numeric_limits<qint64>::min();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Normal);
    sample.quality.validity = realtime::Validity::Bad;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Indeterminate);
    sample.quality.validity = realtime::Validity::Good;
    for (const realtime::TypedValue value : {realtime::TypedValue{40.0}, realtime::TypedValue{quint64{40}}, realtime::TypedValue{true}}) {
        sample.value = value;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false), alarm::AlarmCondition::Invalid);
    }
}

void TestAlarmRule::comparesBooleanAndDoublePointWithoutCoercion()
{
    auto config = rule();
    auto sample = point();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.value = false;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Normal);
    config.booleanValue = false;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.value = realtime::DoublePointState::On;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);

    config.kind = alarm::AlarmConditionKind::DoublePointEquals;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.value = realtime::DoublePointState::Off;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Normal);
    config.doublePointValue = realtime::DoublePointState::Off;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    for (const auto state : {realtime::DoublePointState::Intermediate,
                             realtime::DoublePointState::Indeterminate}) {
        sample.value = state;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Indeterminate);
    }
    sample.value = false;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);
}

void TestAlarmRule::preservesTypedValuesAndIntegerPrecision()
{
    auto config = rule();
    config.kind = alarm::AlarmConditionKind::AnalogHigh;
    config.threshold = 9007199254740992.0;
    auto sample = point();
    sample.value = qint64{9007199254740993LL};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);
    QCOMPARE(std::get<qint64>(sample.value), qint64{9007199254740993LL});
    sample.value = std::numeric_limits<quint64>::max();
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);
    QCOMPARE(std::get<quint64>(sample.value), std::numeric_limits<quint64>::max());
    sample.value = realtime::DecimalValue{9007199254740993LL, 18};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);
    QCOMPARE(std::get<realtime::DecimalValue>(sample.value).coefficient,
             qint64{9007199254740993LL});
    QCOMPARE(std::get<realtime::DecimalValue>(sample.value).scale, 18);
    sample.value = realtime::EnumerationValue{QStringLiteral("2")};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);
    sample.value = QStringLiteral("9007199254740993");
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Invalid);

    config = rule();
    config.kind = alarm::AlarmConditionKind::QualityAbnormal;
    const realtime::TypedValue values[] = {
        true, realtime::DoublePointState::Intermediate,
        std::numeric_limits<qint64>::min(), std::numeric_limits<quint64>::max(),
        1.25, realtime::DecimalValue{9007199254740993LL, 18},
        realtime::EnumerationValue{QStringLiteral("state-code")}, QString{}};
    for (const auto &value : values) {
        sample.value = value;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
                 alarm::AlarmCondition::Normal);
    }
}

void TestAlarmRule::appliesInclusiveThresholdsAndRecoveryHysteresis()
{
    auto config = rule();
    config.kind = alarm::AlarmConditionKind::AnalogHigh;
    config.threshold = 10.0;
    config.hysteresis = 2.0;
    auto sample = point();
    sample.value = 10.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.value = std::nextafter(10.0, 0.0);
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Normal);
    sample.value = 9.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Abnormal);
    sample.value = std::nextafter(8.0, 10.0);
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Abnormal);
    sample.value = 8.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Normal);

    config.kind = alarm::AlarmConditionKind::AnalogLow;
    sample.value = 10.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.value = std::nextafter(10.0, 20.0);
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
             alarm::AlarmCondition::Normal);
    sample.value = 11.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Abnormal);
    sample.value = std::nextafter(12.0, 10.0);
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Abnormal);
    sample.value = 12.0;
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Normal);
}

void TestAlarmRule::equalityCannotAlternateWithZeroHysteresis()
{
    auto config = rule();
    auto sample = point();
    config.threshold = -10.0;
    sample.value = -10.0;
    for (const auto kind : {alarm::AlarmConditionKind::AnalogHigh,
                            alarm::AlarmConditionKind::AnalogLow}) {
        config.kind = kind;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
                 alarm::AlarmCondition::Abnormal);
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Abnormal);
        sample.value = kind == alarm::AlarmConditionKind::AnalogHigh
            ? std::nextafter(-10.0, -20.0) : std::nextafter(-10.0, 0.0);
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Normal);
        sample.value = -10.0;
    }
}

void TestAlarmRule::rejectsHysteresisRoundedToActivationThreshold()
{
    auto config = rule();
    config.threshold = 1e20;
    config.hysteresis = 1.0;
    auto sample = point();
    sample.value = config.threshold;
    QCOMPARE(config.threshold - config.hysteresis, config.threshold);
    QCOMPARE(config.threshold + config.hysteresis, config.threshold);
    for (const auto kind : {alarm::AlarmConditionKind::AnalogHigh,
                            alarm::AlarmConditionKind::AnalogLow}) {
        config.kind = kind;
        QVERIFY(!alarm::validateAlarmRule(config));
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
                 alarm::AlarmCondition::Invalid);
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Invalid);
        QVERIFY(alarm::alarmRuleFingerprint(config).isEmpty());
    }
}

void TestAlarmRule::qualityRulesDetectAllAbnormalQuality()
{
    const realtime::Quality qualities[] = {
        {realtime::Validity::Suspect, realtime::Freshness::Fresh, false, false, {}},
        {realtime::Validity::Bad, realtime::Freshness::Fresh, false, false, {}},
        {realtime::Validity::Good, realtime::Freshness::Stale, false, false, {}},
        {realtime::Validity::Good, realtime::Freshness::Unknown, false, false, {}},
        {realtime::Validity::Good, realtime::Freshness::Fresh, true, false, {}},
        {realtime::Validity::Good, realtime::Freshness::Fresh, false, true, {}}};
    auto config = rule();
    auto sample = point();
    for (const auto &quality : qualities) {
        sample.quality = quality;
        config.kind = alarm::AlarmConditionKind::BooleanEquals;
        sample.value = true;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
                 alarm::AlarmCondition::Indeterminate);
        config.kind = alarm::AlarmConditionKind::DoublePointEquals;
        sample.value = realtime::DoublePointState::On;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Indeterminate);
        config.kind = alarm::AlarmConditionKind::AnalogHigh;
        sample.value = 10.0;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
                 alarm::AlarmCondition::Indeterminate);
        config.kind = alarm::AlarmConditionKind::QualityAbnormal;
        QCOMPARE(alarm::evaluateAlarmCondition(config, sample, false),
                 alarm::AlarmCondition::Abnormal);
    }
    sample = point();
    sample.sourceTime.reset();
    QCOMPARE(alarm::evaluateAlarmCondition(rule(), sample, false),
             alarm::AlarmCondition::Abnormal);
    sample.sourceTime = realtime::SourceInstant{
        {0, 0}, realtime::TimePrecision::Unknown, false};
    QCOMPARE(alarm::evaluateAlarmCondition(rule(), sample, false),
             alarm::AlarmCondition::Abnormal);
}

void TestAlarmRule::rejectsInvalidRuleConfiguration()
{
    constexpr quint64 dayMillis = 24ULL * 60 * 60 * 1000;
    auto config = rule();
    QVERIFY(alarm::validateAlarmRule(config));
    config.activationDelayMillis = dayMillis;
    config.recoveryDelayMillis = dayMillis;
    QVERIFY(alarm::validateAlarmRule(config));
    config.activationDelayMillis++;
    QVERIFY(!alarm::validateAlarmRule(config));
    config.activationDelayMillis = 0;
    config.recoveryDelayMillis++;
    QVERIFY(!alarm::validateAlarmRule(config));

    QString alarm::AlarmRule::*const ids[] = {
        &alarm::AlarmRule::projectId, &alarm::AlarmRule::nodeId, &alarm::AlarmRule::ruleId,
        &alarm::AlarmRule::ruleVersion, &alarm::AlarmRule::configRevision,
        &alarm::AlarmRule::pointId, &alarm::AlarmRule::bindingId,
        &alarm::AlarmRule::channelId};
    for (const auto member : ids) {
        for (const auto &invalid : {QString{}, QStringLiteral("valid\n"),
                                    QStringLiteral(" invalid"), QString(65, u'a')}) {
            config = rule();
            config.*member = invalid;
            QVERIFY(!alarm::validateAlarmRule(config));
            QCOMPARE(alarm::evaluateAlarmCondition(config, point(), false),
                     alarm::AlarmCondition::Invalid);
            QVERIFY(alarm::alarmRuleFingerprint(config).isEmpty());
        }
    }
    config = rule();
    config.kind = static_cast<alarm::AlarmConditionKind>(-1);
    QVERIFY(!alarm::validateAlarmRule(config));
    config = rule();
    config.doublePointValue = static_cast<realtime::DoublePointState>(99);
    QVERIFY(!alarm::validateAlarmRule(config));
    for (const auto state : {realtime::DoublePointState::Intermediate,
                             realtime::DoublePointState::Indeterminate}) {
        config = rule();
        config.kind = alarm::AlarmConditionKind::DoublePointEquals;
        config.doublePointValue = state;
        QVERIFY(!alarm::validateAlarmRule(config));
    }
    for (const auto kind : {alarm::AlarmConditionKind::BooleanEquals,
                            alarm::AlarmConditionKind::DoublePointEquals,
                            alarm::AlarmConditionKind::QualityAbnormal}) {
        config = rule();
        config.kind = kind;
        config.threshold = 1.0;
        QVERIFY(!alarm::validateAlarmRule(config));
        config.threshold = 0.0;
        config.hysteresis = 0.5;
        QVERIFY(!alarm::validateAlarmRule(config));
    }
    for (const double invalid : {std::numeric_limits<double>::quiet_NaN(),
                                 std::numeric_limits<double>::infinity(),
                                 -std::numeric_limits<double>::infinity()}) {
        config = rule();
        config.kind = alarm::AlarmConditionKind::AnalogHigh;
        config.threshold = invalid;
        QVERIFY(!alarm::validateAlarmRule(config));
        config.threshold = 0.0;
        config.hysteresis = invalid;
        QVERIFY(!alarm::validateAlarmRule(config));
    }
    config = rule();
    config.kind = alarm::AlarmConditionKind::AnalogLow;
    config.hysteresis = -0.5;
    QVERIFY(!alarm::validateAlarmRule(config));
    config.hysteresis = std::numeric_limits<double>::max();
    config.threshold = std::numeric_limits<double>::max();
    QVERIFY(!alarm::validateAlarmRule(config));
    config.threshold = -std::numeric_limits<double>::max();
    QVERIFY(!alarm::validateAlarmRule(config));
}

void TestAlarmRule::rejectsMalformedPointsEvenForQualityRules()
{
    auto config = rule();
    config.kind = alarm::AlarmConditionKind::QualityAbnormal;
    const auto invalid = [&](const realtime::PointState &sample) {
        return alarm::evaluateAlarmCondition(config, sample, true)
            == alarm::AlarmCondition::Invalid;
    };
    auto sample = point();
    sample.pointId = QStringLiteral("other");
    QVERIFY(invalid(sample));
    sample = point();
    sample.bindingId = QStringLiteral("other");
    QVERIFY(invalid(sample));
    sample = point();
    sample.channelId = QStringLiteral("other");
    QVERIFY(invalid(sample));
    sample = point();
    sample.sourceGeneration = 0;
    QVERIFY(invalid(sample));
    sample = point();
    sample.receivedTime.nanos = 1000000000;
    QVERIFY(invalid(sample));
    sample = point();
    sample.sourceTime->instant.nanos = 1000000000;
    QVERIFY(invalid(sample));
    sample = point();
    sample.sourceTime->precision = static_cast<realtime::TimePrecision>(99);
    QVERIFY(invalid(sample));
    for (const auto precision : {realtime::TimePrecision::Second,
                                 realtime::TimePrecision::Millisecond,
                                 realtime::TimePrecision::Microsecond}) {
        sample = point();
        sample.sourceTime->precision = precision;
        sample.sourceTime->instant.nanos = 1;
        QVERIFY(invalid(sample));
    }
    sample = point();
    sample.quality.validity = static_cast<realtime::Validity>(99);
    QVERIFY(invalid(sample));
    sample = point();
    sample.quality.freshness = static_cast<realtime::Freshness>(-1);
    QVERIFY(invalid(sample));
    sample = point();
    sample.quality.raw = realtime::RawQuality{QStringLiteral("iec104\n"), 0};
    QVERIFY(invalid(sample));
    sample.quality.raw = realtime::RawQuality{QStringLiteral("iec104"),
                                             std::numeric_limits<quint64>::max()};
    QCOMPARE(alarm::evaluateAlarmCondition(config, sample, true),
             alarm::AlarmCondition::Normal);
    const realtime::TypedValue invalidValues[] = {
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        static_cast<realtime::DoublePointState>(99),
        realtime::DecimalValue{1, -1}, realtime::DecimalValue{1, 19},
        realtime::EnumerationValue{}, realtime::EnumerationValue{QString(129, u'a')},
        QString(4097, u'a')};
    for (const auto &value : invalidValues) {
        sample = point();
        sample.quality.validity = realtime::Validity::Bad;
        sample.value = value;
        QVERIFY(invalid(sample));
    }
}

void TestAlarmRule::fingerprintsExplicitRuleFieldsDeterministically()
{
    const auto config = rule();
    const QByteArray fingerprint = alarm::alarmRuleFingerprint(config);
    QCOMPARE(fingerprint.size(), qsizetype{64});
    QCOMPARE(fingerprint, fingerprint.toLower());
    QCOMPARE(QByteArray::fromHex(fingerprint).size(), qsizetype{32});
    QCOMPARE(fingerprint, alarm::alarmRuleFingerprint(rule()));
    auto changed = config;
    QString alarm::AlarmRule::*const ids[] = {
        &alarm::AlarmRule::projectId, &alarm::AlarmRule::nodeId, &alarm::AlarmRule::ruleId,
        &alarm::AlarmRule::ruleVersion, &alarm::AlarmRule::configRevision,
        &alarm::AlarmRule::pointId, &alarm::AlarmRule::bindingId,
        &alarm::AlarmRule::channelId};
    for (const auto member : ids) {
        changed = config;
        changed.*member += QStringLiteral("-2");
        QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    }
    changed = config;
    changed.booleanValue = false;
    QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    changed = config;
    changed.doublePointValue = realtime::DoublePointState::Off;
    QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    changed = config;
    changed.kind = alarm::AlarmConditionKind::QualityAbnormal;
    QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    changed = config;
    changed.activationDelayMillis = 1;
    QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    changed = config;
    changed.recoveryDelayMillis = 1;
    QVERIFY(fingerprint != alarm::alarmRuleFingerprint(changed));
    changed = config;
    changed.threshold = -0.0;
    changed.hysteresis = -0.0;
    QCOMPARE(fingerprint, alarm::alarmRuleFingerprint(changed));

    changed = config;
    changed.kind = alarm::AlarmConditionKind::AnalogHigh;
    changed.threshold = 10.0;
    const auto analogFingerprint = alarm::alarmRuleFingerprint(changed);
    changed.threshold = std::nextafter(10.0, 20.0);
    QVERIFY(analogFingerprint != alarm::alarmRuleFingerprint(changed));
    changed.threshold = 10.0;
    changed.hysteresis = 1.0;
    QVERIFY(analogFingerprint != alarm::alarmRuleFingerprint(changed));
}

QTEST_MAIN(TestAlarmRule)
#include "test_alarm_rule.moc"
