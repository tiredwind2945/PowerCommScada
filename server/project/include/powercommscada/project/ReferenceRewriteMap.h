#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringView>

namespace powercommscada::project {

/// 克隆导入使用“对象类型 + 稳定 ID”重写引用；名称永不参与身份匹配。
class ReferenceRewriteMap
{
public:
    bool add(QStringView objectType, QStringView sourceId, QStringView targetId,
             QString *error = nullptr);
    QString rewrite(QStringView objectType, QStringView sourceId) const;
    bool contains(QStringView objectType, QStringView sourceId) const;
    qsizetype size() const;

private:
    static QString key(QStringView objectType, QStringView objectId);

    QHash<QString, QString> m_targetsBySource;
    QSet<QString> m_claimedTargets;
};

}  // namespace powercommscada::project
