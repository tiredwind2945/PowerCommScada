#pragma once

#include "powercommscada/app/ModuleDescriptor.h"

#include <QHash>
#include <QStringList>
#include <QVector>

namespace powercommscada::app {

/// 校验模块依赖并管理启动/停止顺序。
///
/// 注册顺序不决定启动顺序；依赖图决定启动顺序。启动失败时已经启动的模块按
/// 逆序回滚，正常停止同样逆序执行，避免组合根依赖隐式初始化顺序。
class ModuleRegistry
{
public:
    bool add(ModuleDescriptor descriptor, QString *error = nullptr);
    bool startAll(QString *error = nullptr);
    void stopAll();

    bool isStarted() const;
    QStringList registeredModuleIds() const;
    QStringList startedModuleIds() const;

private:
    bool resolveStartOrder(QVector<int> *order, QString *error) const;
    bool visit(int index, QVector<int> *states, QVector<int> *order,
               QStringList *path, QString *error) const;

    QVector<ModuleDescriptor> m_modules;
    QHash<QString, int> m_indexById;
    QVector<int> m_startedOrder;
};

}  // namespace powercommscada::app
