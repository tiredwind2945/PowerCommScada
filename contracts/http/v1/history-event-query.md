# Persisted event history query v1

`GET /api/v1/history/events` uses the same current-session `history.read` point-scoped authorization as point history. Required query fields are `projectId`, `pointId`, `fromSeconds`, `fromNanos`, `throughSeconds`, `throughNanos`, `limit` (1..500). Time range is received-time `[from, through)`. The optional cursor is the complete set `afterSeconds`, `afterNanos`, `afterNodeId`, `afterStreamId`, `afterSequence`.

Response follows [`history-event-response.schema.json`](history-event-response.schema.json). `schemaVersion: 1` contains projectId, pointId, from, through, truncated, nextAfter and samples. Each sample is `{projectId,nodeId,streamId,event}`; event is the original pointTransition object from Forward v1 EventBatch, including eventId, stable sequence, effectiveConfigRevision, sourceGeneration, original typed value/quality/sourceTime/receivedTime and origin. No Forward instance/session or point-stream sequence is fabricated. No cursor may bypass per-request authorization.

Published history policies have optional `inputSource` with `realtime` default. Only `events` policies select event history. Realtime history skips these points. Event recovery loads the policy from each event's original published revision. Original source times are never replaced by receive times. Event history does not run control, alarm or notification actions, and does not send targetCommitted.

Current-session authorization is independently reloaded before reading and before returning, including empty pages, cursors and storage failures. Revoked or expired sessions return 401; an active session losing the point-scoped action returns 403; unavailable, stale or timed-out authorization returns 503 without using a cached grant. The shared bounded task, all-or-nothing and error rules are in [history-query-authorization.md](history-query-authorization.md).

The live managed query may add `centerIngestedAt` on the sample wrapper for locally recorded ingress evidence. It is null for old, restored, or no-longer-retained raw inputs. `HISTORY_EVENT_CURSOR_EXPIRED` (409) instructs readers to start again within the retained range; no position advances. The original event remains unchanged.

### Recent events across points

On the read route only, `order=desc` requests newest-first order (all cursor tuple fields reversed). In this mode `pointId` may be omitted, returning `pointId: ""` and samples across the caller's readable point scopes in the specified project. The cursor is still the last returned row and the range stays fixed while paging. Samples may include `pointName` from the event's configuration revision; it does not confer access. A combined page has no single per-point retention boundary (`retainedFrom: null`). Existing single-point requests and exports retain their original semantics.

Newest-first rows may include `pointStateSemantics` (operator-confirmed mapping) and `pointUnit` from the exact event configuration revision, separately from the original event payload. If no verified mapping is available, the display falls back to the raw state. These fields do not assert a previous state and are not part of snapshot export.
