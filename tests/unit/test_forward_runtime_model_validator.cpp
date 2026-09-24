#include "powercommscada/integration/forward/RuntimeModelValidator.h"

#include <QTest>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodeljsoncodec.h>
#endif

using powercommscada::integration::forward_::FrameworkAppRuntimeModelValidator;

class TestForwardRuntimeModelValidator : public QObject
{
    Q_OBJECT
private slots:
    void rejectsWhenUnavailableOrInvalid();
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    void validatesCanonicalModelWithFramework();
#endif
};

void TestForwardRuntimeModelValidator::rejectsWhenUnavailableOrInvalid()
{
    const FrameworkAppRuntimeModelValidator validator;
    const auto invalid = validator.validate(QByteArrayLiteral("{\"schemaVersion\":5}"));
    QVERIFY(!invalid.valid);
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    QCOMPARE(invalid.diagnosticCode, QStringLiteral("FRAMEWORK_MODEL_DECODE_FAILED"));
#else
    QCOMPARE(invalid.diagnosticCode, QStringLiteral("FRAMEWORK_APP_VALIDATOR_UNAVAILABLE"));
#endif
}

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
void TestForwardRuntimeModelValidator::validatesCanonicalModelWithFramework()
{
    using namespace PowerComm::App;
    const FrameworkAppRuntimeModelValidator validator;
    ProjectModel model;
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    QVERIFY(validator.validate(encoded.value()).valid);

    QByteArray noncanonical = encoded.value();
    noncanonical.append(' ');
    QCOMPARE(validator.validate(noncanonical).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_NOT_CANONICAL"));

    model.points.append(PointDefinition{});
    const auto invalidPoint = ProjectModelJsonCodec::encode(model);
    QVERIFY(invalidPoint);
    QCOMPARE(validator.validate(invalidPoint.value()).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_STATIC_INVALID"));

    model.points.clear();
    ChannelDefinition channel;
    channel.id = {QStringLiteral("channel-1")};
    channel.name = QStringLiteral("IEC61850 测试通道");
    channel.protocol = ProtocolKind::Iec61850;
    channel.role = ChannelRole::Client;
    Iec61850ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    config.expectedIed = QStringLiteral("IED1");
    config.defaultAccessPoint = QStringLiteral("AP1");
    config.scdResourceId = QStringLiteral("scd-1");
    channel.config = config;
    model.channels.append(channel);
    const auto missingResource = ProjectModelJsonCodec::encode(model);
    QVERIFY(missingResource);
    QCOMPARE(validator.validate(missingResource.value()).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_RESOURCE_UNRESOLVED"));
}
#endif

QTEST_APPLESS_MAIN(TestForwardRuntimeModelValidator)
#include "test_forward_runtime_model_validator.moc"
