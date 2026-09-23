#include "powercommscada/project/ProjectRevision.h"

#include <QRegularExpression>

namespace powercommscada::project {

bool ProjectRevision::operator==(const ProjectRevision &other) const
{
    return revisionId == other.revisionId && projectId == other.projectId
        && basedOnRevisionId == other.basedOnRevisionId
        && revisionNumber == other.revisionNumber && status == other.status
        && changeNote == other.changeNote && rowVersion == other.rowVersion
        && createdAtUtc == other.createdAtUtc
        && updatedAtUtc == other.updatedAtUtc;
}

QString projectRevisionStatusName(ProjectRevisionStatus status)
{
    switch (status) {
    case ProjectRevisionStatus::Draft:
        return QStringLiteral("draft");
    case ProjectRevisionStatus::Published:
        return QStringLiteral("published");
    }
    return {};
}

bool parseProjectRevisionStatus(QStringView text, ProjectRevisionStatus *status)
{
    if (!status)
        return false;
    if (text == QStringLiteral("draft")) {
        *status = ProjectRevisionStatus::Draft;
        return true;
    }
    if (text == QStringLiteral("published")) {
        *status = ProjectRevisionStatus::Published;
        return true;
    }
    return false;
}

bool validateProjectRevision(const ProjectRevision &revision, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(revision.revisionId).hasMatch()
        || !idPattern.match(revision.projectId).hasMatch()
        || (!revision.basedOnRevisionId.isEmpty()
            && !idPattern.match(revision.basedOnRevisionId).hasMatch())
        || revision.basedOnRevisionId == revision.revisionId) {
        if (error)
            *error = QStringLiteral("工程修订稳定 ID 或基线引用无效");
        return false;
    }
    if (revision.revisionNumber == 0 || revision.rowVersion == 0
        || revision.changeNote.size() > 500
        || (revision.createdAtUtc.isValid() != revision.updatedAtUtc.isValid())
        || (revision.createdAtUtc.isValid()
            && (revision.createdAtUtc.timeSpec() != Qt::UTC
                || revision.updatedAtUtc.timeSpec() != Qt::UTC
                || revision.updatedAtUtc < revision.createdAtUtc))) {
        if (error)
            *error = QStringLiteral("工程修订版本、说明或时间无效");
        return false;
    }
    return true;
}

}  // namespace powercommscada::project
