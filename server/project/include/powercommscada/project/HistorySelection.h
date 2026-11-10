#pragma once

#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/screens/ScreenScene.h"

#include <QMap>
#include <QStringList>

namespace powercommscada::project {

struct SelectedHistoryPoint {
    history::HistoryRecordPolicy policy;
    QStringList screenIds;
    bool manuallySelected = false;
};

struct HistorySelectionPreview {
    QString projectId;
    QString revisionId;
    quint64 revisionRowVersion = 0;
    QMap<QString, SelectedHistoryPoint> points;
    // All screen references, including points not selected for history. These
    // are candidates only and never alter the persisted selection.
    QMap<QString, QStringList> screenReferences;
    QMap<QString, LogicalPointType> pointTypes;
    QMap<QString, QString> selectedPointNames;
};

/// Resolve explicitly selected points, annotating them with screen references.
/// A screen reference alone never selects a point. The output is replaced only
/// when all references, policies and the selected-point budget are valid.
bool resolveHistorySelection(QStringView projectId, QStringView revisionId,
                             const QVector<LogicalPoint> &points,
                             const QVector<screens::ScreenSceneRecord> &screens,
                             const QMap<QString, history::HistoryRecordPolicy> &manualPolicies,
                             QMap<QString, SelectedHistoryPoint> *selection,
                             QString *error = nullptr);

/// Explicitly add the points bound to the given screens to a policy set.
/// Existing policies are preserved; failures leave the output untouched.
bool addScreenHistoryPoints(QStringView projectId, QStringView revisionId,
                            const QVector<LogicalPoint> &points,
                            const QVector<screens::ScreenSceneRecord> &screens,
                            const QStringList &screenIds,
                            const QMap<QString, history::HistoryRecordPolicy> &manualPolicies,
                            QMap<QString, history::HistoryRecordPolicy> *result,
                            QString *error = nullptr);

}  // namespace powercommscada::project
