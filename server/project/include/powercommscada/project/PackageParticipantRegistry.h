#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace powercommscada::project {

enum class PackageCoverage
{
    FullProject,
    FullBackup,
    SanitizedTemplate,
};

/// 模块在工程包中的版本、依赖和覆盖范围声明。真实读写器后续挂接到同一 participantId。
struct PackageParticipantDescriptor
{
    QString participantId;
    QString moduleId;
    quint32 schemaVersion = 0;
    QStringList dependencies;
    QVector<PackageCoverage> coverage;
    // Zero denotes a participant predating source-schema tracking. Complete
    // instance manifests only require participants present at their source.
    quint32 introducedSourceSchemaVersion = 0;
};

class PackageParticipantRegistry
{
public:
    bool add(PackageParticipantDescriptor descriptor, QString *error = nullptr);

    QVector<PackageParticipantDescriptor> descriptors() const;
    bool resolveOrder(PackageCoverage coverage,
                      QVector<PackageParticipantDescriptor> *ordered,
                      QString *error = nullptr) const;

private:
    bool visit(qsizetype index, PackageCoverage coverage, QVector<int> *states,
               QVector<PackageParticipantDescriptor> *ordered, QStringList *path,
               QString *error) const;
    qsizetype indexOf(QStringView participantId) const;

    QVector<PackageParticipantDescriptor> m_descriptors;
};

}  // namespace powercommscada::project
