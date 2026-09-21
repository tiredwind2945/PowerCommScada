#include "powercommscada/project/ReferenceRewriteMap.h"

namespace powercommscada::project {

bool ReferenceRewriteMap::add(QStringView objectType, QStringView sourceId,
                              QStringView targetId, QString *error)
{
    const QChar separator(0x001f);
    if (objectType.isEmpty() || sourceId.isEmpty() || targetId.isEmpty()
        || objectType.contains(separator) || sourceId.contains(separator)
        || targetId.contains(separator)) {
        if (error)
            *error = QStringLiteral("引用重写映射包含空字段或保留分隔字符");
        return false;
    }

    const QString sourceKey = key(objectType, sourceId);
    const QString targetKey = key(objectType, targetId);
    if (m_targetsBySource.contains(sourceKey)) {
        if (error)
            *error = QStringLiteral("源引用重复映射：%1/%2").arg(objectType, sourceId);
        return false;
    }
    if (m_claimedTargets.contains(targetKey)) {
        if (error)
            *error = QStringLiteral("多个源引用不能映射到同一目标：%1/%2")
                         .arg(objectType, targetId);
        return false;
    }

    m_targetsBySource.insert(sourceKey, targetId.toString());
    m_claimedTargets.insert(targetKey);
    return true;
}

QString ReferenceRewriteMap::rewrite(QStringView objectType, QStringView sourceId) const
{
    return m_targetsBySource.value(key(objectType, sourceId));
}

bool ReferenceRewriteMap::contains(QStringView objectType, QStringView sourceId) const
{
    return m_targetsBySource.contains(key(objectType, sourceId));
}

qsizetype ReferenceRewriteMap::size() const
{
    return m_targetsBySource.size();
}

QString ReferenceRewriteMap::key(QStringView objectType, QStringView objectId)
{
    // add() 已拒绝 U+001F，避免简单拼接产生歧义。
    return objectType.toString() + QChar(0x001f) + objectId.toString();
}

}  // namespace powercommscada::project
