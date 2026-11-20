# 逐点覆盖读取 v2

保留 `/api/v1/realtime/points/latest`、`set` 及原 WS 路由、逐点授权和分页预算。只有读取新覆盖目录时响应 `schemaVersion:2`；旧路径保持 v1 字节语义。点集外层 v2 可同时包含旧节点 v1 项，新节点项增加 `coverage`，不公开未授权点的目录或依赖。

`coverage` 的字段为 `schemaVersion:1`、`catalogSha256`（64 小写十六进制）、`pointAvailability`（`current/missingFirstValue/sourceUnavailable/channelDisconnected/awaitingBaseline`）、`streamTrusted`、`baselineSequence`（十进制字符串）、`bindingId`、`channelId`。这是显示解释，不是控制或业务授权凭据。

已有真实值但不可用时外层 `availability:stale`，原值、品质和双时标保持；从未观测则 `availability:unavailable, point:null`，点集中 `state:null` 并保留该项 `coverage`。健康点 `current` 仍可携带真实坏品质。共同流失效覆盖逐点状态，绝不因点标记 current 将陈旧流重新解释为可用。缺失点恢复后沿原订阅更新，撤权仍清除所有值和覆盖信息。

读取结果仅说明已授权请求范围的数据状态；不能推断工程配置已应用，也不能将一页全部可用显示为全站正常。
