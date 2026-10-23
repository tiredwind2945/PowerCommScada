#!/usr/bin/env python3
"""Boundary tests for the published v2 contract (no network resolution)."""
import copy
import json
from pathlib import Path
import unittest
import jsonschema

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = json.loads((ROOT / 'contracts/equipment/v2/equipment-scope.schema.json').read_text())

class ScopeContract(unittest.TestCase):
    def validate(self, kind, value):
        jsonschema.Draft202012Validator({**SCHEMA, '$ref': '#/$defs/' + kind}).validate(value)

    def assignment(self):
        return dict(schemaVersion=2, projectId='p', revisionId='r', expectedRevisionRowVersion='4', operationId='op',
                    changes=[dict(pointId='point', ownerType='equipment', ownerId='device', expectedRowVersion='0')])

    def test_schema_and_routes(self):
        jsonschema.Draft202012Validator.check_schema(SCHEMA)
        api = json.loads((ROOT / 'contracts/equipment/v2/openapi.json').read_text())
        self.assertEqual(len(api['paths']), 7)
        self.assertIn('put', api['paths']['/api/v2/equipment/point-assignments'])

    def test_assignment_and_explicit_unassigned(self):
        value = self.assignment(); self.validate('assignmentRequest', value)
        value['changes'][0].update(ownerType='unassigned', ownerId='')
        self.validate('assignmentRequest', value)

    def test_forged_trust_and_approval_rejected(self):
        for key in ('approved', 'trustedAncestors', 'scopeGraphVersion', 'actorId'):
            value = self.assignment(); value[key] = True
            with self.assertRaises(jsonschema.ValidationError): self.validate('assignmentRequest', value)

    def test_owner_and_cas_types(self):
        for patch in ({'ownerType':'unassigned'}, {'ownerId':''}, {'ownerType':'channel'}, {'expectedRowVersion':1}):
            value=self.assignment(); value['changes'][0].update(patch)
            with self.assertRaises(jsonschema.ValidationError): self.validate('assignmentRequest',value)
        value=self.assignment(); value['expectedRevisionRowVersion']=2
        with self.assertRaises(jsonschema.ValidationError): self.validate('assignmentRequest',value)

    def test_bounded_changes(self):
        for count in (0,101):
            value=self.assignment(); value['changes']*=count
            with self.assertRaises(jsonschema.ValidationError): self.validate('assignmentRequest',value)

    def test_confirm_only_server_plan(self):
        value=dict(schemaVersion=2,projectId='p',planId='plan',expectedPlanRowVersion='1',contentSha256='a'*64,operationId='op')
        self.validate('confirmationRequest',value)
        value['approved']=True
        with self.assertRaises(jsonschema.ValidationError): self.validate('confirmationRequest',value)

    def test_no_arbitrary_policy(self):
        for policy in ('exact_v1','descendant_read_v1'): self.validate('scopeMatchPolicy',policy)
        for policy in ('descendant_write_v1','read','*'):
            with self.assertRaises(jsonschema.ValidationError): self.validate('scopeMatchPolicy',policy)

if __name__=='__main__': unittest.main()
