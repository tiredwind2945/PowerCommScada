#!/usr/bin/env python3
"""Public retention commands, scoped source identities and durable response proofs."""
import copy
from datetime import datetime
import json
from pathlib import Path
import unittest

import jsonschema

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = json.loads((ROOT / 'contracts/http/v1/retention-tasks.schema.json').read_text())
SHA = 'a' * 64
WHEN = '2026-10-24T00:00:00.000Z'
FORMATS = jsonschema.FormatChecker()


@FORMATS.checks('date-time', raises=ValueError)
def valid_date_time(value):
    # Keep the test deterministic when jsonschema's optional RFC3339 package
    # is absent. The contract's UTC regex separately requires exact .mmmZ.
    return not isinstance(value, str) or datetime.fromisoformat(value.replace('Z', '+00:00')) is not None


def target(kind='eventInputs'):
    raw = kind in ('eventInputs', 'recoveryObservations')
    return dict(kind=kind, projectId='project', pointId='' if raw else 'point',
                nodeId='node' if raw else '', streamId='stream' if raw else '')


def record(kind, payload, source=None, identity=None):
    return dict(schemaVersion=1, recordType=kind, recordId=identity or kind,
                target=copy.deepcopy(source or target()), rowVersion='1', payload=payload)


def policy(source=None):
    return record('policy', dict(enabled=False, retentionDays=1095, rowsPerSecond=100), source, SHA)


def task(source=None):
    return dict(schemaVersion=1, projectId='project', taskId='task',
                record=record('task', dict(state='prepared', actorId='actor', sessionId='session',
                    authzVersion='1', policyVersion='2', cutoff=WHEN, createdAt=WHEN,
                    expiresAt=WHEN, nextEligibleAt=WHEN, sourceCeiling='5', chunkOrdinal='0',
                    committedRows='0', committedBytes='0', activeChunkId='', lastChunkId='', blockedReason=''), source),
                activeChunk=None, reconciliationRequired=False)


def chunk(source=None):
    source = source or target()
    raw = source['kind'] in ('eventInputs', 'recoveryObservations')
    return record('chunk', dict(taskId='task', ordinal='1', state='prepared',
                  **{'from': '1' if raw else dict(seconds='0', nanos=0)},
                  through='3' if raw else dict(seconds='1', nanos=0), headVersion='1',
                  candidateCount='2', candidateBytes='100', candidateSha256=SHA,
                  dependencySha256=SHA, commitDependencySha256='', preparedAt=WHEN, committedAt=None), source)


def configure():
    return dict(schemaVersion=1, action='configure', operationId='operation', target=target(),
                expectedRowVersion='1', enabled=True, retentionDays=365, rowsPerSecond=20)


def command(action='configure'):
    if action == 'configure':
        request = {key: value for key, value in configure().items() if key not in ('schemaVersion', 'operationId')}
        result = dict(schemaVersion=1, operationId='operation', result=policy())
    else:
        request = dict(action=action, projectId='project', taskId='task', expectedRowVersion='1')
        result = task() | dict(operationId='operation')
    return record('command', dict(actorId='actor', action=action, request=request,
                  requestSha256=SHA, result=result, createdAt=WHEN), identity='operation')


class RetentionTaskContracts(unittest.TestCase):
    def validate(self, name, value):
        jsonschema.Draft202012Validator(SCHEMA | {'$ref': '#/$defs/' + name},
            format_checker=FORMATS).validate(value)

    def reject(self, name, value):
        with self.assertRaises(jsonschema.ValidationError):
            self.validate(name, value)

    def test_schema_is_valid(self):
        jsonschema.Draft202012Validator.check_schema(SCHEMA)

    def test_only_real_point_or_raw_node_stream_identity(self):
        for kind in ('history', 'soe', 'eventInputs', 'recoveryObservations'):
            self.validate('target', target(kind))
        for patch in ({'pointId': 'fake'}, {'nodeId': ''}, {'streamId': ''}, {'kind': 'producer'},
                      {'kind': 'eventHistory'}, {'projectId': 'project\n'}, {'approved': True}):
            self.reject('target', target() | patch)
        self.reject('target', target('history') | dict(nodeId='fake'))

    def test_management_commands_require_original_operation_and_cas(self):
        self.validate('action', configure())
        for name in ('start', 'resume', 'cancel'):
            value = dict(schemaVersion=1, action=name, projectId='project', taskId='task',
                         expectedRowVersion='1', operationId='original-operation')
            self.validate('action', value)
            self.reject('action', {key: item for key, item in value.items() if key != 'operationId'})
            self.reject('action', value | dict(approved=True))
        for key in ('operationId', 'expectedRowVersion'):
            self.reject('configure', {key2: value for key2, value in configure().items() if key2 != key})
        self.reject('configure', configure() | dict(cutoff=WHEN))
        self.reject('control', dict(schemaVersion=1, action='step', projectId='project', taskId='task',
                                   expectedRowVersion='1', operationId='operation'))

    def test_create_and_get_preserve_the_original_task_or_command_identity(self):
        value = dict(schemaVersion=1, action='create', projectId='project', taskId='original-task',
                     target=target(), expectedPolicyRowVersion='1')
        self.validate('create', value)
        self.reject('create', value | dict(operationId='replacement'))
        self.validate('query', dict(projectId='project', taskId='original-task'))
        self.validate('commandQuery', dict(projectId='project', operationId='original-operation'))
        self.reject('commandQuery', dict(projectId='project', operationId='original-operation', taskId='task'))

    def test_policy_payload_is_complete_bounded_and_strict(self):
        self.validate('policyRecord', policy())
        for patch in ({'rowsPerSecond': 1001}, {'retentionDays': 0}, {'enabled': 'true'},
                      {'actorId': 'forged'}, {'checkpointBase64': 'YQ=='}):
            value = policy(); value['payload'].update(patch); self.reject('policyRecord', value)
        value = policy(); value['payload'].pop('rowsPerSecond'); self.reject('policyRecord', value)

    def test_task_response_checks_durable_budget_and_has_no_untyped_payload(self):
        self.validate('taskResponse', task())
        for patch in ({'chunkOrdinal': '4097'}, {'committedRows': '1000001'},
                      {'committedBytes': '1073741825'}, {'sourceCeiling': '18446744073709551616'},
                      {'cutoff': '2026-02-30T00:00:00.000Z'}, {'state': 'ready'}, {'approved': True}):
            value = task(); value['record']['payload'].update(patch); self.reject('taskResponse', value)
        value = task(); value['record']['payload'] = {}; self.reject('taskResponse', value)
        self.reject('taskResponse', task() | dict(reconciliationRequired=True))

    def test_raw_and_point_chunk_positions_cannot_be_mixed(self):
        for kind in ('history', 'soe', 'eventInputs', 'recoveryObservations'):
            source = target(kind); value = task(source)
            value['record']['payload']['activeChunkId'] = 'chunk'
            value.update(activeChunk=chunk(source), reconciliationRequired=True)
            self.validate('taskResponse', value)
            wrong = copy.deepcopy(value)
            wrong['activeChunk']['payload']['from'] = dict(seconds='0', nanos=0) if kind in ('eventInputs', 'recoveryObservations') else '1'
            self.reject('taskResponse', wrong)
            value['activeChunk']['target'] = target('history' if kind != 'history' else 'eventInputs')
            self.reject('taskResponse', value)
        value = chunk(); value['payload']['candidateBytes'] = '8388609'; self.reject('chunkRecord', value)

    def test_get_original_command_returns_frozen_typed_request_and_result(self):
        for action in ('configure', 'start', 'resume', 'cancel'):
            self.validate('commandResponse', command(action))
        value = command(); value['payload']['request']['approved'] = True; self.reject('commandResponse', value)
        value = command(); value['payload']['result']['result']['payload'] = {}; self.reject('commandResponse', value)
        value = command('start'); value['payload']['request']['action'] = 'cancel'; self.reject('commandResponse', value)
        value = command(); value['payload']['request']['target'] = target('history'); self.reject('commandResponse', value)
        value = command(); value['payload']['createdAt'] = '2026-10-24T00:00:00+00:00'; self.reject('commandResponse', value)

    def test_public_inspection_has_scoped_watermarks_and_unfrozen_candidate(self):
        source = target(); value = dict(schemaVersion=1, target=source, policy=policy(),
            head=record('rawHead', dict(retainedFrom='1', sourceNextSequence='1', baselineSha256='',
                        lastTaskId='', lastChunkId=''), identity=SHA),
            dependencies=dict(retainedFrom='1', sourceNextSequence='5', consumers=[dict(consumerId='consumer',
                nextSequence='5', rowVersion='1', checkpointSha256=SHA)], intervals=[], proofSha256=SHA,
                blockers=[], complete=True),
            candidate=dict(**{'from': '1'}, through='3', rows='2', bytes='100', frozen=False),
            blockers=['RETENTION_DISABLED'], cleanupEligible=False)
        self.validate('inspectResponse', value)
        for mutate in (lambda v: v['dependencies']['consumers'][0].update(checkpointBase64='YQ=='),
                       lambda v: v['candidate'].update(frozen=True),
                       lambda v: v.update(cleanupEligible=True),
                       lambda v: v.update(baselineEvidence={}),
                       lambda v: v['candidate'].update(rows='1001')):
            wrong = copy.deepcopy(value); mutate(wrong); self.reject('inspectResponse', wrong)

    def test_history_producer_protection_excludes_global_counts_and_soe(self):
        value = dict(schemaVersion=1, target=target('history'), policy=policy(target('history')),
            head=dict(enabled=False, retentionDays=1095, rowVersion='0', retainedFrom=None),
            candidate=dict(**{'from': dict(seconds='-9223372036854775808', nanos=0)},
                through=dict(seconds='0', nanos=0), rows='0', bytes='0', frozen=False),
            blockers=['RETENTION_DISABLED', 'NO_ELIGIBLE_PREFIX'], cleanupEligible=False,
            producerProtection=dict(state='running', protectedFrom=dict(seconds='0', nanos=0),
                minimumAcceptedAt=dict(seconds='0', nanos=0), unclean=False, lastFailureCode=''))
        self.validate('inspectResponse', value)
        for key in ('runId', 'nextSequence', 'retiredThrough', 'pendingCount', 'pendingBytes'):
            wrong = copy.deepcopy(value); wrong['producerProtection'][key] = '1'; self.reject('inspectResponse', wrong)
        value['target'] = target('soe'); self.reject('inspectResponse', value)


if __name__ == '__main__':
    unittest.main()
