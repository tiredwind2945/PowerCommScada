#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/integration/forward/ConfigPublication.h"

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>
#endif

namespace powercommscada::integration::forward_ {

bool FrameworkAppRuntimeModelValidator::available() const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    return true;
#else
    return false;
#endif
}

RuntimeModelValidation FrameworkAppRuntimeModelValidator::validate(
    QByteArrayView modelJson) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (modelJson.isEmpty() || modelJson.size() > ForwardConfigCodec::MaximumModelBytes)
        return {false, QStringLiteral("MODEL_SIZE_INVALID")};
    const QByteArray bytes = modelJson.toByteArray();
    const auto decoded = PowerComm::App::ProjectModelJsonCodec::decode(bytes);
    if (!decoded || decoded.value().schemaVersion != 6)
        return {false, QStringLiteral("FRAMEWORK_MODEL_DECODE_FAILED")};
    const auto canonical = PowerComm::App::ProjectModelJsonCodec::encode(decoded.value());
    if (!canonical || canonical.value() != bytes)
        return {false, QStringLiteral("FRAMEWORK_MODEL_NOT_CANONICAL")};
    const PowerComm::App::ProjectValidator staticValidator;
    if (!staticValidator.validate(decoded.value()).isValid())
        return {false, QStringLiteral("FRAMEWORK_MODEL_STATIC_INVALID")};
    const PowerComm::App::ProjectPreflightValidator preflightValidator;
    if (!preflightValidator.validate(decoded.value(), {}).isValid())
        return {false, QStringLiteral("FRAMEWORK_MODEL_RESOURCE_UNRESOLVED")};
    return {true, {}};
#else
    Q_UNUSED(modelJson)
    return {false, QStringLiteral("FRAMEWORK_APP_VALIDATOR_UNAVAILABLE")};
#endif
}

} // namespace powercommscada::integration::forward_
