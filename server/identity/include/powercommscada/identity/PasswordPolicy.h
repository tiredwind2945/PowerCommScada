#pragma once

#include <QString>
#include <QStringView>

namespace powercommscada::identity {

/// 新建/重置/自助修改使用同一策略；不会改变旧凭据的验证语义。
struct PasswordPolicy {
    int minimumCharacters = 15;
    int maximumCharacters = 1024;
    bool valid() const;
    bool accepts(QStringView password, QStringView username = {}) const;
};

} // namespace powercommscada::identity
