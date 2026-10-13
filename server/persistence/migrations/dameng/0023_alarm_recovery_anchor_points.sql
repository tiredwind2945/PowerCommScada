CREATE TABLE alarm_recovery_anchor_points (
    anchor_ordinal BIGINT NOT NULL,project_id VARCHAR(64) NOT NULL,point_id VARCHAR(64) NOT NULL,
    point_bytes BLOB NOT NULL,rules_json BLOB NOT NULL,evidence_sha256 VARBINARY(32) NOT NULL,
    PRIMARY KEY (anchor_ordinal,point_id),
    FOREIGN KEY (anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal)
)
