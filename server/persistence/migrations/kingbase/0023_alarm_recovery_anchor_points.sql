CREATE TABLE alarm_recovery_anchor_points (
    anchor_ordinal BIGINT NOT NULL,project_id VARCHAR(64) NOT NULL,point_id VARCHAR(64) NOT NULL,
    point_bytes BYTEA NOT NULL,rules_json BYTEA NOT NULL,evidence_sha256 BYTEA NOT NULL,
    PRIMARY KEY (anchor_ordinal,point_id),
    FOREIGN KEY (anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal),
    CHECK (OCTET_LENGTH(point_bytes) BETWEEN 1 AND 32768),
    CHECK (OCTET_LENGTH(rules_json) BETWEEN 2 AND 2097152)
)
