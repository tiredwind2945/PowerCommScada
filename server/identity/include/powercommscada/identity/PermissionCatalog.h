#pragma once

#include <QSet>
#include <QString>
#include <QStringView>

namespace powercommscada::identity {

/// 程序内置权限字典。工程包和数据库记录只能引用这里已登记的权限键。
class PermissionCatalog
{
public:
    static const QSet<QString> &knownPermissions();
    static bool contains(QStringView permission);
};

}  // namespace powercommscada::identity
