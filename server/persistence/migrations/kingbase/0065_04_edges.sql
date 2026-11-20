CREATE TABLE IF NOT EXISTS equipment_statistics_edges (
 project_id VARCHAR(64) NOT NULL, run_id VARCHAR(64) NOT NULL, equipment_id VARCHAR(64) NOT NULL, signal_role VARCHAR(8) NOT NULL,
 node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL, sequence BIGINT NOT NULL, utc_ns BIGINT NOT NULL, active SMALLINT NOT NULL,
 PRIMARY KEY(project_id,run_id,equipment_id,signal_role,node_id,stream_id,sequence),
 CHECK(signal_role IN ('running','fault')), CHECK(active IN (0,1)), CHECK(utc_ns>=0), CHECK(sequence>0)
)
