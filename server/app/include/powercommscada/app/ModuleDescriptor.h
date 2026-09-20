#pragma once

#include <QString>
#include <QStringList>

#include <functional>

namespace powercommscada::app {

/// 模块成熟度只用于如实描述当前实现状态，不代表运行健康。
enum class ModuleMaturity
{
    Skeleton,
    Implemented,
};

/// 组合根装配业务模块所需的最小契约。
///
/// 业务模块通过工厂返回该描述，不接触传输实现、数据库句柄或全局 Manager。
/// start/stop 回调后续可替换为真实模块生命周期；空回调表示仅完成边界骨架。
struct ModuleDescriptor
{
    using StartFunction = std::function<bool(QString *error)>;
    using StopFunction = std::function<void()>;

    QString id;
    QStringList dependencies;
    ModuleMaturity maturity = ModuleMaturity::Skeleton;
    StartFunction start;
    StopFunction stop;
};

ModuleDescriptor makeSkeletonModule(QString id, QStringList dependencies = {});

}  // namespace powercommscada::app
