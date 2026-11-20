"""Validate version isolation and missing-value wire shapes without network IO."""
import copy
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator, RefResolver

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = {}
for path in (ROOT / 'contracts').rglob('*.schema.json'):
    schema = json.loads(path.read_text(encoding='utf-8'))
    if '$id' in schema:
        SCHEMAS[schema['$id']] = schema

class LocalOnlyResolver(RefResolver):
    def resolve_remote(self, uri):
        raise RuntimeError('EXTERNAL_SCHEMA_REFERENCE_FORBIDDEN: ' + uri)

def validator(relative):
    schema = json.loads((ROOT / 'contracts' / relative).read_text(encoding='utf-8'))
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema, resolver=LocalOnlyResolver.from_schema(schema, store=SCHEMAS))

def reading():
    return dict(schemaVersion=2, projectId='project', nodeId='node', instanceId='instance',
                configRevision='revision', streamId='stream', sessionEpoch='1', nextSequence='1',
                availability='unavailable', point=None,
                coverage=dict(schemaVersion=1, catalogSha256='a'*64,
                              pointAvailability='missingFirstValue', streamTrusted=True,
                              baselineSequence='0', bindingId='binding', channelId='channel'))

def anchor():
    return dict(protocolVersion='1', schemaVersion=3, messageType='AlarmRecoveryAnchor',
                anchorId='anchor', projectId='project', nodeId='node', instanceId='instance',
                configRevision='revision', pointStreamId='stream', snapshotId='snapshot',
                eventStreamId='events', captureId='capture', sessionEpoch='1',
                pointNextSequence='1', eventReplayFrom='1', eventNextSequence='1',
                snapshotChunksSha256='b'*64, coverage='soeOnly', catalogSha256='a'*64)

class CoverageContracts(unittest.TestCase):
    def test_missing_point_does_not_invent_observation(self):
        v=validator('http/v2/realtime-point-response.schema.json')
        value=reading(); v.validate(value)
        for field in ('sourceGeneration', 'quality', 'sourceTime', 'receivedTime'):
            invalid=copy.deepcopy(value); invalid['coverage'][field]='1'
            self.assertFalse(v.is_valid(invalid), field)
        for version in (1, 3):
            invalid=copy.deepcopy(value); invalid['schemaVersion']=version
            self.assertFalse(v.is_valid(invalid))
        invalid=copy.deepcopy(value); invalid['availability']='current'
        self.assertFalse(v.is_valid(invalid))

    def test_bad_quality_is_current_but_loss_is_stale(self):
        v=validator('http/v2/realtime-point-response.schema.json')
        value=reading(); value['availability']='current'; value['coverage']['pointAvailability']='current'
        value['point']=dict(pointId='point',bindingId='binding',channelId='channel',sourceGeneration='1',
                           value=dict(kind='singlePoint',value=True), sourceTime=None,
                           receivedTime=dict(seconds='1',nanos=0),
                           quality=dict(validity='bad',freshness='fresh',test=False,substituted=False,raw=None))
        v.validate(value)
        value['coverage']['pointAvailability']='channelDisconnected'
        self.assertFalse(v.is_valid(value))
        value['availability']='stale'; v.validate(value)
        value['coverage']['pointAvailability']='current'
        self.assertFalse(v.is_valid(value))
        value['coverage']['streamTrusted']=False; v.validate(value)

    def test_set_missing_metadata_and_legacy_are_distinct(self):
        v=validator('http/v2/realtime-point-set-response.schema.json')
        item=dict(nodeId='node',pointId='point',availability='unavailable',state=None,
                  coverage=reading()['coverage'],configRevision='revision')
        value=dict(schemaVersion=2,projectId='project',points=[item]); v.validate(value)
        del item['configRevision']; self.assertFalse(v.is_valid(value))
        del item['coverage']; v.validate(value)

    def test_anchor_catalog_cannot_be_relabelled_as_old_version(self):
        value=anchor(); validator('forward/v3/alarm-recovery-anchor.schema.json').validate(value)
        for version in (1,2):
            old=copy.deepcopy(value); old['schemaVersion']=version
            self.assertFalse(validator(f'forward/v{version}/alarm-recovery-anchor.schema.json').is_valid(old))
        del value['catalogSha256']
        self.assertFalse(validator('forward/v3/alarm-recovery-anchor.schema.json').is_valid(value))

    def test_mono_cursor_resolves_locally_and_is_paired(self):
        v=validator('forward/v3/alarm-recovery-anchor.schema.json'); value=anchor()
        value['observationBoundaryId']='boundary'
        self.assertFalse(v.is_valid(value))
        value['observationCursor']=dict(streamId='observations',nextSequence='1',lastStoreSequence='0',
                storeThroughSequence='0',monotonicNanos='0',context=dict(projectId='project',nodeId='node',
                configRevision='revision',captureId='capture',monotonicEpoch='epoch'))
        v.validate(value)

    def test_ack_is_persistence_proof_with_catalog(self):
        v=validator('forward/v2/alarm-recovery-anchor-ack.schema.json')
        value={k: anchor()[k] for k in ('protocolVersion','anchorId','projectId','nodeId','instanceId',
                                      'configRevision','sessionEpoch','catalogSha256')}
        value.update(schemaVersion=2,messageType='AlarmRecoveryAnchorAck',status='locallyPersisted')
        v.validate(value)
        value['status']='received'; self.assertFalse(v.is_valid(value))
        value['status']='locallyPersisted'; del value['catalogSha256']; self.assertFalse(v.is_valid(value))

    def test_package_envelope_keeps_independent_archive_version(self):
        v=validator('package/v2/alarm-recovery-anchor-coverage.schema.json')
        value=dict(recordType='alarmRecoveryAnchor',schemaVersion=1,
                   record=dict(schemaVersion=3,ordinal='1',anchor=anchor(),snapshot='AA==',rules=[]))
        v.validate(value)
        value['record']['schemaVersion']=1; self.assertFalse(v.is_valid(value))
        value['record']['schemaVersion']=4; v.validate(value)
        value['schemaVersion']=3; self.assertFalse(v.is_valid(value))

if __name__ == '__main__': unittest.main()
