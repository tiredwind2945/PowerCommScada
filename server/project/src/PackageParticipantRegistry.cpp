#include "powercommscada/project/PackageParticipantRegistry.h"

#include <algorithm>

namespace powercommscada::project {
namespace {

bool covers(const PackageParticipantDescriptor &descriptor, PackageCoverage coverage)
{
    return descriptor.coverage.contains(coverage);
}

}  // namespace

bool PackageParticipantRegistry::add(PackageParticipantDescriptor descriptor, QString *error)
{
    descriptor.participantId = descriptor.participantId.trimmed();
    descriptor.moduleId = descriptor.moduleId.trimmed();

    if (descriptor.participantId.isEmpty() || descriptor.moduleId.isEmpty()
        || descriptor.schemaVersion == 0 || descriptor.coverage.isEmpty()) {
        if (error)
            *error = QStringLiteral("工程包参与器缺少 ID、模块、schemaVersion 或覆盖范围");
        return false;
    }
    if (indexOf(descriptor.participantId) >= 0) {
        if (error)
            *error = QStringLiteral("工程包参与器重复注册：%1").arg(descriptor.participantId);
        return false;
    }

    descriptor.dependencies.removeDuplicates();
    m_descriptors.push_back(std::move(descriptor));
    return true;
}

QVector<PackageParticipantDescriptor> PackageParticipantRegistry::descriptors() const
{
    return m_descriptors;
}

bool PackageParticipantRegistry::resolveOrder(
    PackageCoverage coverage, QVector<PackageParticipantDescriptor> *ordered,
    QString *error) const
{
    if (!ordered) {
        if (error)
            *error = QStringLiteral("工程包参与器排序输出不能为空");
        return false;
    }
    ordered->clear();

    QVector<int> states(m_descriptors.size(), 0);
    QStringList path;
    for (qsizetype index = 0; index < m_descriptors.size(); ++index) {
        if (covers(m_descriptors[index], coverage) && states[index] == 0
            && !visit(index, coverage, &states, ordered, &path, error)) {
            ordered->clear();
            return false;
        }
    }
    return true;
}

bool PackageParticipantRegistry::visit(
    qsizetype index, PackageCoverage coverage, QVector<int> *states,
    QVector<PackageParticipantDescriptor> *ordered, QStringList *path,
    QString *error) const
{
    if ((*states)[index] == 2)
        return true;
    if ((*states)[index] == 1) {
        if (error) {
            QStringList cycle = *path;
            cycle.push_back(m_descriptors[index].participantId);
            *error = QStringLiteral("工程包参与器依赖循环：%1").arg(cycle.join(" -> "));
        }
        return false;
    }

    (*states)[index] = 1;
    path->push_back(m_descriptors[index].participantId);
    for (const QString &dependencyId : m_descriptors[index].dependencies) {
        const qsizetype dependencyIndex = indexOf(dependencyId);
        if (dependencyIndex < 0 || !covers(m_descriptors[dependencyIndex], coverage)) {
            if (error) {
                *error = QStringLiteral("工程包参与器 %1 缺少覆盖当前包类型的依赖：%2")
                             .arg(m_descriptors[index].participantId, dependencyId);
            }
            path->removeLast();
            return false;
        }
        if (!visit(dependencyIndex, coverage, states, ordered, path, error)) {
            path->removeLast();
            return false;
        }
    }
    path->removeLast();
    (*states)[index] = 2;
    ordered->push_back(m_descriptors[index]);
    return true;
}

qsizetype PackageParticipantRegistry::indexOf(QStringView participantId) const
{
    for (qsizetype index = 0; index < m_descriptors.size(); ++index) {
        if (m_descriptors[index].participantId == participantId)
            return index;
    }
    return -1;
}

}  // namespace powercommscada::project
