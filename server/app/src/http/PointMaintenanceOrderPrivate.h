#pragma once

#include "powercommscada/project/LogicalPoint.h"
#include <QSet>

namespace powercommscada::app {

// A typed channel page is ordered by its lowest matching IOA. Its
// predecessor is an ID anchor only, not a lexical lower bound.
class PointMaintenanceOrder
{
public:
    PointMaintenanceOrder(QString channelId, QString predecessor)
        : m_channelId(channelId), m_previousId(predecessor)
    {
        if(!predecessor.isEmpty()) m_seen.insert(predecessor);
    }

    bool accept(const project::LogicalPoint &point)
    {
        quint32 ioa=0x1000000;
        for(const auto &input:point.iec104Inputs)
            if(input.channelId==m_channelId&&input.ioa<ioa) ioa=input.ioa;
        if(ioa==0x1000000||m_seen.contains(point.pointId))
            return false;
        if(m_started&&(ioa<m_previousIoa||(ioa==m_previousIoa&&point.pointId<=m_previousId)))
            return false;
        m_seen.insert(point.pointId);
        m_previousIoa=ioa;
        m_previousId=point.pointId;
        m_started=true;
        return true;
    }

private:
    QString m_channelId, m_previousId;
    QSet<QString> m_seen;
    quint32 m_previousIoa=0;
    bool m_started=false;
};

} // namespace powercommscada::app
