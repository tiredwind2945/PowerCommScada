#pragma once
#include "powercommscada/identity/ForwardNodeTrust.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>

namespace powercommscada::persistence::mysql {
class MySqlForwardNodeTrustRepository final : public identity::IForwardNodeTrustRepository {
public:
    ~MySqlForwardNodeTrustRepository() override;
    static DbResult<std::unique_ptr<MySqlForwardNodeTrustRepository>> connect(const MySqlProbeConfig &, QStringView password);
    DbResult<std::optional<identity::ForwardNodeCredential>> find(QStringView nodeId) override;
    DbResult<identity::ForwardNodeCredential> replace(const identity::ForwardNodeMutation &) override;
private:
    class Impl;
    explicit MySqlForwardNodeTrustRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
