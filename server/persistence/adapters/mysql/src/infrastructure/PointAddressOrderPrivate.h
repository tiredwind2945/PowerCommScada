#pragma once

#include <QString>

namespace powercommscada::persistence::mysql {

// Typed maintenance pages use the lowest IOA in the selected channel, then
// stable ID for ties. The alias is a caller-supplied constant, not query data.
// Bind channelId before LIMIT/OFFSET. Unfiltered cursor readers keep ID order.
inline QString pointAddressOrderSql(const QString &tableAlias)
{
    return QStringLiteral(
        " ORDER BY COALESCE((SELECT MIN(addr.ioa) FROM logical_points AS address_point "
        "JOIN JSON_TABLE(address_point.iec104_inputs,'$[*]' COLUMNS("
        "channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.channelId',"
        "ioa INT UNSIGNED PATH '$.ioa')) AS addr ON addr.channel_id=? "
        "WHERE address_point.revision_id=%1.revision_id AND address_point.point_id=%1.point_id),16777216),%1.point_id")
        .arg(tableAlias);
}

} // namespace powercommscada::persistence::mysql
