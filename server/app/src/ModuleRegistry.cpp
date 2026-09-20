#include "powercommscada/app/ModuleRegistry.h"

#include <utility>

namespace powercommscada::app {

bool ModuleRegistry::add(ModuleDescriptor descriptor, QString *error)
{
    const QString id = descriptor.id.trimmed();
    if (id.isEmpty()) {
        if (error)
            *error = QStringLiteral("模块 ID 不能为空");
        return false;
    }
    if (m_indexById.contains(id)) {
        if (error)
            *error = QStringLiteral("模块重复注册：%1").arg(id);
        return false;
    }
    if (!m_startedOrder.isEmpty()) {
        if (error)
            *error = QStringLiteral("模块已启动，不能继续注册：%1").arg(id);
        return false;
    }

    descriptor.id = id;
    m_indexById.insert(id, m_modules.size());
    m_modules.push_back(std::move(descriptor));
    return true;
}

bool ModuleRegistry::startAll(QString *error)
{
    if (!m_startedOrder.isEmpty()) {
        if (error)
            *error = QStringLiteral("模块已经启动");
        return false;
    }

    QVector<int> order;
    if (!resolveStartOrder(&order, error))
        return false;

    for (const int index : order) {
        ModuleDescriptor &module = m_modules[index];
        QString moduleError;
        if (module.start && !module.start(&moduleError)) {
            for (auto it = m_startedOrder.crbegin(); it != m_startedOrder.crend(); ++it) {
                const auto &started = m_modules[*it];
                if (started.stop)
                    started.stop();
            }
            m_startedOrder.clear();
            if (error) {
                *error = QStringLiteral("模块 %1 启动失败：%2")
                             .arg(module.id,
                                  moduleError.isEmpty() ? QStringLiteral("未提供原因")
                                                        : moduleError);
            }
            return false;
        }
        m_startedOrder.push_back(index);
    }
    return true;
}

void ModuleRegistry::stopAll()
{
    for (auto it = m_startedOrder.crbegin(); it != m_startedOrder.crend(); ++it) {
        const auto &module = m_modules[*it];
        if (module.stop)
            module.stop();
    }
    m_startedOrder.clear();
}

bool ModuleRegistry::isStarted() const
{
    return !m_modules.isEmpty() && m_startedOrder.size() == m_modules.size();
}

QStringList ModuleRegistry::registeredModuleIds() const
{
    QStringList result;
    result.reserve(m_modules.size());
    for (const auto &module : m_modules)
        result.push_back(module.id);
    return result;
}

QStringList ModuleRegistry::startedModuleIds() const
{
    QStringList result;
    result.reserve(m_startedOrder.size());
    for (const int index : m_startedOrder)
        result.push_back(m_modules[index].id);
    return result;
}

bool ModuleRegistry::resolveStartOrder(QVector<int> *order, QString *error) const
{
    QVector<int> states(m_modules.size(), 0);
    QStringList path;
    for (int index = 0; index < m_modules.size(); ++index) {
        if (states[index] == 0 && !visit(index, &states, order, &path, error))
            return false;
    }
    return true;
}

bool ModuleRegistry::visit(int index, QVector<int> *states, QVector<int> *order,
                           QStringList *path, QString *error) const
{
    if ((*states)[index] == 2)
        return true;
    if ((*states)[index] == 1) {
        if (error) {
            QStringList cycle = *path;
            cycle.push_back(m_modules[index].id);
            *error = QStringLiteral("模块依赖存在循环：%1").arg(cycle.join(QStringLiteral(" -> ")));
        }
        return false;
    }

    (*states)[index] = 1;
    path->push_back(m_modules[index].id);
    for (const QString &dependency : m_modules[index].dependencies) {
        const auto dependencyIt = m_indexById.constFind(dependency);
        if (dependencyIt == m_indexById.cend()) {
            if (error) {
                *error = QStringLiteral("模块 %1 依赖未注册模块：%2")
                             .arg(m_modules[index].id, dependency);
            }
            path->removeLast();
            return false;
        }
        if (!visit(dependencyIt.value(), states, order, path, error)) {
            path->removeLast();
            return false;
        }
    }
    path->removeLast();
    (*states)[index] = 2;
    order->push_back(index);
    return true;
}

}  // namespace powercommscada::app
