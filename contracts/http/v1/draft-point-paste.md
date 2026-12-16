# Managed IEC 104 draft point paste (v1)

`POST /api/v1/draft-points/paste` uses the draft point editor's session,
CSRF and project-scoped `point.edit` permission. One JSON request, up to
128 KiB, writes between 1 and 100 points to a draft. It does not publish
the draft or contact runtime endpoints.

The request envelope contains `schemaVersion: "1"`, `projectId`,
`revisionId`, `expectedRevisionRowVersion`, and a `points` array. Each
point uses the single point creation fields `pointId`, `name`, `unit`,
`type`, `iec104Inputs`, `historyPolicy`, and optional `stateSemantics`.
Types: `single_point`, `double_point`, `analog`, `counter`. All rows
must use the same type and one enabled binding on the same IEC 104
channel. Point and binding IDs and addresses must not repeat within the
batch. Addresses use the range 1–16777215 and need not be consecutive
for append if an address is already used. The server rejects append when
any requested address is occupied, regardless of its type.

To insert, supply all of `referencePointId`, `expectedReferenceRowVersion`
and `shiftGeneratedAddresses: true`. This acknowledges that this address
segment is generated and may shift. The reference must be an unchanged
point of the same type with one enabled binding to the same channel. The
new addresses must begin at the reference address plus one and be consecutive.
Existing affected single-binding points in the same address family are moved
as far as necessary to clear the insertion; gaps absorb the shift. An unsafe
range (duplicate addresses, different family, disabled or multiple bindings,
address overflow or more than 10,000 points to shift) rejects the whole insert.

On success, HTTP 201 returns `schemaVersion: "1"`, `projectId`, `revisionId`,
the new `revisionRowVersion` and `pointIds` in input order. The revision
increments once. Point changes and induced address shifts share the draft
version check and one transaction. A conflict (409) requires a fresh
preview. After `DRAFT_POINT_RESULT_UNKNOWN` or missing response, read the
draft and the original point IDs to resolve the result before retrying.
