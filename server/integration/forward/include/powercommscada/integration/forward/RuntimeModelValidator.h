#pragma once

#include <QByteArrayView>
#include <QString>

namespace powercommscada::integration::forward_ {

struct RuntimeModelValidation
{
    bool valid = false;
    QString diagnosticCode;
};

class IRuntimeModelValidator
{
public:
    virtual ~IRuntimeModelValidator() = default;
    virtual RuntimeModelValidation validate(QByteArrayView modelJson) const = 0;
};

// Uses PowerCommFramework/app when the optional package is linked. Without it,
// validation fails closed; no publish request can be built from this adapter.
class FrameworkAppRuntimeModelValidator final : public IRuntimeModelValidator
{
public:
    bool available() const;
    RuntimeModelValidation validate(QByteArrayView modelJson) const override;
};

} // namespace powercommscada::integration::forward_
