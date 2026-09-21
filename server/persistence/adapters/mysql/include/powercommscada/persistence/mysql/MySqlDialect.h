#pragma once

#include "powercommscada/persistence/DbContracts.h"

namespace powercommscada::persistence::mysql {

class MySqlDialect final : public ISqlDialect
{
public:
    QString id() const override;
    QString placeholder(qsizetype oneBasedIndex) const override;
    QString quoteWhitelistedIdentifier(QStringView identifier) const override;
};

}  // namespace powercommscada::persistence::mysql
