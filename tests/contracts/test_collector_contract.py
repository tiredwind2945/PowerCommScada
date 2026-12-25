"""Collector wire contract checks; runtime scope/sequence checks remain native/Web tests."""
import copy
import json
from pathlib import Path
import unittest
import jsonschema

ROOT = Path(__file__).resolve().parents[2]
CONTRACTS = ROOT / 'contracts'


def validator(path):
    schema = json.loads((CONTRACTS / path).read_text())
    dependencies = [path, 'http/v1/realtime-point-response.schema.json', 'http/v2/realtime-point-response.schema.json']
    store = {}
    for dependency in dependencies:
        value = json.loads((CONTRACTS / dependency).read_text())
        store[value['$id']] = value
    jsonschema.Draft202012Validator.check_schema(schema)
    return jsonschema.Draft202012Validator(schema, resolver=jsonschema.RefResolver.from_schema(schema, store=store))


class CollectorContractTest(unittest.TestCase):
    def test_graph_version_snapshot_and_staged_restore(self):
        api = json.loads((CONTRACTS / 'screens/v1/openapi.json').read_text())
        endpoint = api['paths']['/api/v1/screens/versions']
        base = 'https://powercomm.local/contracts/'
        root = base + 'screens/v1/openapi.json'
        store = {root: api}
        for path in ('screens/v1/scene.schema.json', 'equipment/v1/equipment-directory.schema.json'):
            store[base + path] = dict(json.loads((CONTRACTS / path).read_text()), **{'$id': base + path})

        def check(body):
            return jsonschema.Draft202012Validator(body['content']['application/json']['schema'],
                resolver=jsonschema.RefResolver(root, api, store=store))

        read = check(endpoint['get']['responses']['200'])
        restore = check(endpoint['post']['requestBody'])
        receipt = check(endpoint['post']['responses']['201'])
        scene = json.loads((CONTRACTS / 'screens/v1/examples/primary-wiring.scene.json').read_text())
        directory = json.loads((CONTRACTS / 'equipment/v1/primary-wiring.example.json').read_text())
        context = dict(schemaVersion=1, projectId=scene['projectId'])
        page = dict(context, projectRowVersion='3', activeRevisionId='active')
        version = dict(revisionId='first', revisionNumber='1', revisionRowVersion='9',
                       basedOnRevisionId=None, status='published', updatedAtUtc='2026-12-23T08:00:00.000Z',
                       changeNote='一次接线图')
        listing = dict(page, versions=[version], nextBeforeRevisionNumber=None)
        read.validate(listing)
        self.assertFalse(read.is_valid(dict(listing, versions=[version] * 51)))
        self.assertFalse(read.is_valid(dict(listing, versions=[dict(version, status='pending')])))
        sheet = dict(screenId=scene['screenId'], rowVersion='4', scene=scene)
        detail = dict(page, version=version, directory=directory, directoryRowVersion='5', screens=[sheet])
        read.validate(detail)
        read.validate(dict(detail, publicationCheck=dict(ready=True, message='')))
        self.assertFalse(read.is_valid(dict(detail, publicationCheck=dict(ready='true'))))
        read.validate(dict(detail, directory=None, directoryRowVersion='0', screens=[]))
        self.assertFalse(read.is_valid(dict(detail, screens=[dict(sheet, rowVersion=4)])))
        self.assertFalse(read.is_valid(dict(detail, versions=[])))
        request = dict(context, revisionId='new', sourceRevisionId='first', expectedSourceRowVersion='9',
                       expectedProjectRowVersion='3', expectedActiveRevisionId='active', changeNote='恢复一次接线图')
        restore.validate(request)
        for field in request:
            self.assertFalse(restore.is_valid({k: v for k, v in request.items() if k != field}))
        for extra in (dict(directory=directory), dict(screens=[sheet]), dict(publish=True),
                      dict(expectedSourceRowVersion='0'), dict(expectedActiveRevisionId=None)):
            self.assertFalse(restore.is_valid(dict(request, **extra)))
        result = dict(context, version=dict(version, revisionId='new', basedOnRevisionId='active',
                                            status='draft', revisionNumber='3', revisionRowVersion='1'))
        receipt.validate(result)
        self.assertFalse(receipt.is_valid(dict(result, activeRevisionId='new')))

    def test_station_joint_save_and_server_owned_rollback(self):
        api = json.loads((CONTRACTS / 'screens/v1/openapi.json').read_text())
        params = api['paths']['/api/v1/screens/draft']['get']['parameters']
        self.assertEqual(next(p for p in params if p['name'] == 'requireComplete')['schema']['const'], True)
        schemas = api['components']['schemas']
        root = 'https://powercomm.local/contracts/screens/v1/openapi.json'
        store = {}
        for ref in ('screens/v1/scene.schema.json', 'equipment/v1/equipment-directory.schema.json'):
            schema = json.loads((CONTRACTS / ref).read_text())
            schema['$id'] = 'https://powercomm.local/contracts/' + ref
            store[schema['$id']] = schema
        check = jsonschema.Draft202012Validator(schemas['ScreenBatchRequest'],
            resolver=jsonschema.RefResolver(root, schemas['ScreenBatchRequest'], store=store))
        scene = json.loads((CONTRACTS / 'screens/v1/examples/primary-wiring.scene.json').read_text())
        directory = json.loads((CONTRACTS / 'equipment/v1/primary-wiring.example.json').read_text())
        common = dict(schemaVersion=1, projectId=scene['projectId'], revisionId='draft', operationId='save')
        item = dict(scene=scene, expectedScreenRowVersion='1')
        base = dict(schemaVersion=1, expectedDirectoryRowVersion='3')
        plain = dict(common, expectedRevisionRowVersion='5', screens=[item])
        joint = dict(plain, wiringUpdate=dict(base, directory=directory))
        new_item = dict(item, expectedScreenRowVersion='0')
        create = dict(joint, screens=[new_item], wiringUpdate=dict(base, directory=directory, createScreens=True))
        rollback = dict(plain, operationId='recover', screens=[], wiringUpdate=dict(base, rollbackOf='save'))
        for valid in (plain, dict(plain, screens=[new_item]), joint, create, rollback):
            check.validate(valid)
        for invalid in (dict(plain, screens=[]), dict(joint, screens=[]), dict(rollback, screens=[item]),
                        dict(joint, screens=[new_item]), dict(create, screens=[item]),
                        dict(create, screens=[new_item, item]), dict(create, screens=[]),
                        dict(create, wiringUpdate=dict(base, directory=directory, createScreens=False)),
                        dict(rollback, wiringUpdate=dict(base, rollbackOf='save', createScreens=True)),
                        dict(joint, screens=[item]*17), dict(joint, wiringUpdate=base),
                        dict(joint, wiringUpdate=dict(base, directory=directory, rollbackOf='save')),
                        dict(rollback, wiringUpdate=dict(base, rollbackOf='save', wiringBefore={})),
                        dict(rollback, wiringUpdate=dict(base, rollbackOf='save', expectedDirectoryRowVersion='0'))):
            self.assertFalse(check.is_valid(invalid))
        result = jsonschema.Draft202012Validator(schemas['ScreenBatchResult'])
        saved = dict(common, revisionRowVersion='7', directoryRowVersion='4',
                     screens=[dict(screenId=scene['screenId'], rowVersion='2')])
        result.validate(saved)
        result.validate(dict(saved, operationId='recover', rollbackOf='save'))
        first = dict(saved, createdScreens=True, screens=[dict(screenId=scene['screenId'], rowVersion='1')])
        removed = dict(first, operationId='recover', rollbackOf='save',
                       screens=[dict(screenId=scene['screenId'], rowVersion='0')])
        result.validate(first)
        result.validate(removed)
        for invalid in (dict(saved, createdScreens=True), dict(saved, screens=removed['screens']),
                        dict(first, screens=removed['screens']), dict(first, createdScreens=False),
                        dict(removed, screens=first['screens']), dict(first, rollbackOf='save'),
                        {k: v for k, v in removed.items() if k != 'createdScreens'}):
            self.assertFalse(result.is_valid(invalid))
        self.assertFalse(result.is_valid(dict(saved, wiringBefore={})))
        del saved['directoryRowVersion']
        result.validate(saved)
        self.assertFalse(result.is_valid(dict(saved, rollbackOf='save')))
        self.assertFalse(result.is_valid(dict(saved, createdScreens=True, screens=first['screens'])))

    def test_station_template_only_contains_portable_roles(self):
        root = CONTRACTS / 'screens/v1'
        schema = json.loads((root / 'station-template.schema.json').read_text())
        jsonschema.Draft202012Validator.check_schema(schema)
        check = jsonschema.Draft202012Validator(schema)
        sample = json.loads((root / 'examples/double-bus.station-template.json').read_text())
        check.validate(sample)
        self.assertFalse(check.is_valid(dict(sample, schemaVersion=2)))
        self.assertFalse(check.is_valid(dict(sample, stationId='source')))
        self.assertFalse(check.is_valid(dict(sample, schemes=[])))
        feeder = next(b for b in sample['schemes'][0]['bays'] if b['kind'] == 'feeder')
        device = next(d for d in feeder['devices'] if d['kind'] == 'breaker')
        for target, field in ((feeder, 'name'), (feeder['nodes'][0], 'nodeId'), (device, 'equipmentId'),
                              (device, 'pointId'), (device, 'slotId'), (device, 'states')):
            target[field] = 'source'
            self.assertFalse(check.is_valid(sample), field)
            del target[field]
        device['points'] = ['position', 'position']
        self.assertFalse(check.is_valid(sample))

    def test_primary_wiring_members_are_typed_and_scoped(self):
        check = validator('screens/v1/scene.schema.json')
        example = json.loads((CONTRACTS / 'screens/v1/examples/primary-wiring.scene.json').read_text())
        directory = json.loads((CONTRACTS / 'equipment/v1/primary-wiring.example.json').read_text())
        check.validate(example)
        validator('equipment/v1/equipment-directory.schema.json').validate(directory)
        self.assertEqual(example['projectId'], directory['projectId'])
        expected = [(d['equipmentId'], t['terminalId'], t['nodeId'])
                    for d in directory['primaryWiring']['devices'] for t in d['terminals'] if t['nodeId']]
        actual = [(e['equipmentId'], e['primaryRef']['terminalId'], e['primaryRef']['nodeId'])
                  for e in example['elements'] if e.get('primaryRef', {}).get('role') == 'lead']
        self.assertCountEqual(actual, expected)
        scene = dict(schemaVersion=1, projectId='p', screenId='a', name='一次接线', width=800,
                     height=480, background='#ffffff', gridSize=10, resources=[])
        item = dict(id='out', x=10, y=20, width=30, height=30, rotation=0, layer=2,
                    templateVersion=1, stroke='#334455', fill='none', strokeWidth=2, text='')
        device = dict(item, kind='breaker', equipmentId='device',
                      primaryRef=dict(schemaVersion=1, role='device'))
        node = dict(item, kind='busbar', id='bus', electrical=dict(role='node', voltageV=10000, terminal=0),
                    primaryRef=dict(schemaVersion=1, role='node', nodeId='N'))
        lead = dict(item, kind='wire', id='wire', equipmentId='device',
                    startAnchor=dict(elementId='out', terminal=1), endAnchor=dict(elementId='bus', busRatio=.5),
                    points=[dict(x=15, y=0), dict(x=15, y=15)],
                    primaryRef=dict(schemaVersion=1, role='lead', terminalId='input', nodeId='N'))
        for member in [node, device, lead,
                       dict(item, kind='text', primaryRef=dict(schemaVersion=1, role='nodeLabel', nodeId='N', baseText='母线')),
                       dict(item, kind='text', equipmentId='device', primaryRef=dict(schemaVersion=1, role='deviceLabel', baseText='开关'))]:
            check.validate(dict(scene, elements=[member]))
            for data in [dict(schemaVersion=2), dict(role='other'), dict(extra='x'), dict(terminalId=''),
                         dict(nodeId='n/1'), dict(baseText=' ')]:
                broken = dict(member, primaryRef=dict(member['primaryRef'], **data))
                self.assertFalse(check.is_valid(dict(scene, elements=[broken])))
            template = dict(schemaVersion=1, id='t', name='模板', width=300, height=300, elements=[member], resources=[])
            self.assertFalse(check.is_valid(dict(scene, elements=[], componentTemplates=[template])))
        for broken in [dict(node, equipmentId='device'), dict(node, electrical=None), dict(lead, startAnchor=lead['endAnchor']),
                       dict(device, kind='ellipse'), dict(device, modelRef=dict(schemaVersion=1, role='symbol', baseline='0'*16))]:
            self.assertFalse(check.is_valid(dict(scene, elements=[broken])))

    def test_model_members_are_scoped_closed_and_role_specific(self):
        check = validator('screens/v1/scene.schema.json')
        scene = dict(schemaVersion=1, projectId='p', screenId='a', name='设备', width=800,
                     height=480, background='#ffffff', gridSize=10, resources=[])
        item = dict(id='out', x=10, y=20, width=30, height=30, rotation=0, layer=2,
                    templateVersion=1, stroke='#334455', fill='none', strokeWidth=2, text='')
        for role, kind in [('frame', 'rectangle'), ('symbol', 'breaker'), ('title', 'text'),
                           ('subtitle', 'text'), ('slotLabel', 'text'), ('slotValue', 'value')]:
            ref = dict(schemaVersion=1, role=role, baseline='0123456789abcdef')
            if role.startswith('slot'):
                ref['slotId'] = 'current'
            member = dict(item, kind=kind, modelRef=ref, equipmentId='device')
            check.validate(dict(scene, elements=[member]))
            invalid = [dict(item, kind=kind, modelRef=ref),
                       dict(member, groupId='g', componentRef=dict(templateId='t', memberId='m'))]
            for patch in [dict(schemaVersion=2), dict(role='other'), dict(unknown=''),
                          dict(baseline='0123456789abcdef\n'), dict(baseline='ABCDEF0123456789'),
                          dict(slotId='invalid/id')]:
                invalid.append(dict(member, modelRef=dict(ref, **patch)))
            alternate = dict(ref)
            if role.startswith('slot'):
                del alternate['slotId']
            else:
                alternate['slotId'] = 'position'
            invalid.append(dict(member, modelRef=alternate))
            if role != 'symbol':
                invalid.append(dict(member, kind='disconnector'))
            for candidate in invalid:
                self.assertFalse(check.is_valid(dict(scene, elements=[candidate])), candidate)

    def test_electrical_roles_are_closed_and_terminal_specific(self):
        check = validator('screens/v1/scene.schema.json')
        scene = dict(schemaVersion=1, projectId='p', screenId='a', name='示例', width=800,
                     height=480, background='#ffffff', gridSize=10, resources=[])
        item = dict(id='out', kind='terminal', x=10, y=20, width=30, height=30, rotation=0,
                    layer=2, templateVersion=1, stroke='#334455', fill='none', strokeWidth=2, text='')
        port = dict(role='port', terminal=1, voltageV=10000, peerId='in')
        node = dict(role='node', terminal=0, voltageV=10000)
        source = dict(role='source', terminal=1, voltageV=10000, threshold=10.25)
        link = dict(item, linkScreenId='b', electrical=port)
        contact = dict(item, kind='busbar', electrical=node)
        supply = dict(item, kind='generator', electrical=source)
        binding = dict(pointId='value', nodeId='node', property='value', unit='V', decimals=1, states=[])
        for symbol in [link, contact, supply, dict(supply, kind='battery', electrical=dict(source,terminal=2)),
                       dict(supply, binding=binding), dict(contact, kind='junction', electrical=dict(node,terminal=1))]:
            check.validate(dict(scene, elements=[symbol]))
        for invalid in [
                dict(item, electrical=port), dict(link, kind='acSource'), dict(link, electrical=dict(port, peerId='')),
                dict(link, electrical=dict(port, terminal=0)), dict(link, electrical=dict(port, threshold=0)),
                dict(contact, linkScreenId='b'), dict(contact, electrical=dict(node, terminal=1)),
                dict(contact, electrical=dict(node, voltageV=0)), dict(contact, electrical=dict(node, voltageV=1.1)),
                dict(contact, electrical=dict(node, voltageV=2000001)), dict(contact, electrical=dict(node, peerId='x')),
                dict(supply, electrical=dict(source, terminal=2)), dict(supply, electrical=dict(source, threshold=-1)),
                dict(supply, electrical=dict(source, threshold=1e13)), dict(supply, electrical=dict(source, script='')),
                dict(supply, kind='terminal'), dict(supply, binding=dict(binding, property='state')),
                dict(supply, bindingSlot=dict(key='value', label='量测', property='value', unit='V', decimals=1)),
                dict(supply, groupId='g', componentRef=dict(templateId='t', memberId='m'))]:
            self.assertFalse(check.is_valid(dict(scene, elements=[invalid])), invalid)
        ports = [dict(link, id=f'out-{i}', electrical=dict(port, peerId=f'in-{i}')) for i in range(17)]
        check.validate(dict(scene, elements=ports[:16]))
        self.assertFalse(check.is_valid(dict(scene, elements=ports)))

    def test_unbound_dynamic_example_drawings(self):
        check = validator('screens/v1/scene.schema.json')
        scenes = {}
        for name in ('demo-main', 'demo-east'):
            scene = json.loads((CONTRACTS / 'screens/v1/examples' / (name + '.scene.json')).read_text())
            check.validate(scene)
            self.assertEqual(scene['screenId'], name)
            for element in scene['elements']:
                self.assertFalse({'binding', 'statusBindings', 'equipmentId'} & element.keys())
            scenes[name] = scene
        panels = {e['panel']['type']: e for e in scenes['demo-main']['elements'] if 'panel' in e}
        self.assertEqual(set(panels), {'embed', 'history', 'alarms'})
        self.assertEqual(panels['embed']['linkScreenId'], scenes['demo-east']['screenId'])

    def test_dynamic_rules_and_monitoring_panels(self):
        check = validator('screens/v1/scene.schema.json')
        symbol = dict(id='label', kind='rectangle', x=10, y=20, width=180, height=120, rotation=0,
                      layer=2, templateVersion=1, stroke='#334455', fill='none', strokeWidth=2, text='')
        scene = dict(schemaVersion=1, projectId='p', screenId='s', name='回路监视', width=800,
                     height=480, background='#ffffff', gridSize=10, elements=[symbol], resources=[])
        condition = dict(source='primary', op='gt', value='25.4')
        rule = dict(match='all', conditions=[condition, dict(elementId='hist', source='trip', op='eq', value='on')],
                    effect='label', color='#fd22ab', text='回路跳闸')
        dynamic = dict(symbol, displayRules=[rule])
        binding = dict(pointId='p1', nodeId='n1', property='value', unit='A', decimals=1, states=[])
        history = dict(symbol, id='hist', panel=dict(type='history', minutes=1440), binding=binding)
        alarms = dict(symbol, id='alarms', panel=dict(type='alarms', severity='major', rows=12, unconfirmed=True))
        embed = dict(symbol, id='embed', panel=dict(type='embed'), linkScreenId='child')
        check.validate(dict(scene, elements=[dynamic, history, alarms, embed]))
        for invalid in [[], [rule] * 9, [dict(rule, conditions=[])], [dict(rule, conditions=[condition] * 9)],
                        [dict(rule, text=' ')], [dict(rule, effect='execute')], [dict(rule, color='red')],
                        [dict(rule, extra=True)], [dict(rule, match='some')]]:
            self.assertFalse(check.is_valid(dict(scene, elements=[dict(symbol, displayRules=invalid)])))
        for invalid in [dict(condition, source='bad'), dict(condition, op='>'), dict(condition, script=''),
                        dict(condition, value=1), dict(condition, value=''), dict(condition, value='x' * 65)]:
            item = dict(symbol, displayRules=[dict(rule, conditions=[invalid])])
            self.assertFalse(check.is_valid(dict(scene, elements=[item])))
        for invalid in [dict(history, kind='bar'), dict(history, rotation=90), dict(history, equipmentId='d'),
                        dict(history, displayRules=[rule]), dict(history, binding=dict(binding, property='state')),
                        dict(history, linkScreenId='child'), dict(history, panel=dict(type='history', minutes=45)),
                        dict(alarms, binding=binding), dict(alarms, linkScreenId='child'),
                        dict(alarms, panel=dict(alarms['panel'], severity='unknown')),
                        dict(alarms, panel=dict(alarms['panel'], unconfirmed=1)),
                        dict(alarms, panel=dict(alarms['panel'], rows=13)), dict(embed, binding=binding),
                        dict(symbol, panel=dict(type='embed')), dict(embed, panel=dict(type='embed', url='url'))]:
            self.assertFalse(check.is_valid(dict(scene, elements=[invalid])), invalid)
        for panel, limit in [(history, 4), (alarms, 2), (embed, 4)]:
            copies = [dict(panel, id=f'panel{i}') for i in range(limit + 1)]
            check.validate(dict(scene, elements=copies[:-1]))
            self.assertFalse(check.is_valid(dict(scene, elements=copies)))
        for item in [dynamic, alarms]:
            template = dict(schemaVersion=1, id='unit', name='监视', width=240, height=160,
                            elements=[item], resources=[])
            self.assertFalse(check.is_valid(dict(scene, componentTemplates=[template])))

    def test_master_and_instance_membership_are_optional_and_strict(self):
        check = validator('screens/v1/scene.schema.json')
        member = dict(id='device', kind='breaker', x=80, y=140, width=40, height=60,
                      rotation=0, layer=3, templateVersion=1, stroke='#475569', fill='none',
                      strokeWidth=2, text='')
        master = dict(id='switch', version=1)
        snapshot = dict(schemaVersion=1, id='switch-v1', name='开关', width=200, height=200,
                        master=master, elements=[member], resources=[])
        ref = dict(templateId=snapshot['id'], memberId=member['id'])
        instance = dict(member, id='breaker-1', groupId='feeder', componentRef=ref)
        scene = dict(schemaVersion=1, projectId='p', screenId='s', name='主接线',
                     width=800, height=480, background='#ffffff', gridSize=20,
                     elements=[instance], resources=[], componentTemplates=[snapshot])
        check.validate(scene)
        check.validate(dict(scene, componentTemplates=[dict(snapshot, master=dict(master, version=1000000))]))
        for invalid in [None, {}, dict(id='switch'), dict(master, id=''), dict(master, extra=True),
                        *(dict(master, version=v) for v in (0, -1, 1.5, '1', 1000001, True))]:
            self.assertFalse(check.is_valid(dict(scene, componentTemplates=[dict(snapshot, master=invalid)])))
        for invalid in [None, {}, dict(memberId='device'), dict(ref, templateId=''),
                        dict(ref, memberId='invalid id'), dict(ref, version=1)]:
            self.assertFalse(check.is_valid(dict(scene, elements=[dict(instance, componentRef=invalid)])))
        self.assertFalse(check.is_valid(dict(scene, elements=[dict(member, componentRef=ref)])))
        self.assertFalse(check.is_valid(dict(scene, componentTemplates=[dict(snapshot, elements=[instance])])))

    def test_optional_drawing_layers_and_component_scope(self):
        check = validator('screens/v1/scene.schema.json')
        symbol = dict(id='breaker', kind='breaker', x=80, y=140, width=40, height=60,
                      rotation=0, layer=3, templateVersion=1, stroke='#475569', fill='none',
                      strokeWidth=2, text='')
        scene = dict(schemaVersion=1, projectId='p', screenId='s', name='主接线',
                     width=800, height=480, background='#ffffff', gridSize=20,
                     elements=[symbol], resources=[])
        base = dict(id='base', name='默认层', locked=False, hidden=False)
        primary = dict(id='primary', name='一次设备', locked=True, hidden=True)
        check.validate(scene)
        check.validate(dict(scene, drawingLayers=[base]))
        layered = dict(scene, drawingLayers=[base, primary], elements=[dict(symbol, drawingLayerId='primary')])
        check.validate(layered)
        self.assertFalse(check.is_valid(dict(scene, elements=layered['elements'])))
        self.assertFalse(check.is_valid(dict(layered, drawingLayers=[base])))
        for ref in ['base', '', 'invalid id', None, 1]:
            self.assertFalse(check.is_valid(dict(layered, elements=[dict(symbol, drawingLayerId=ref)])))
        full = [base] + [dict(primary, id=f'id{i}', name=f'层{i}') for i in range(63)]
        check.validate(dict(scene, drawingLayers=full))
        for layers in [None, [], [primary, base], [base, primary, base], [base, primary, primary],
                       full + [primary], [base, dict(primary, extra=True)], [base, dict(primary, locked=1)],
                       [base, dict(primary, hidden='false')], [dict(id='base', name='默认层')]]:
            self.assertFalse(check.is_valid(dict(scene, drawingLayers=layers)))
        for name in ['', ' 首', '尾　', '\ufeff层', '层\n号', 'a\x7fb', 'a\x85b', '层' * 49]:
            self.assertFalse(check.is_valid(dict(scene, drawingLayers=[base, dict(primary, name=name)])))
        component = dict(schemaVersion=1, id='ct', name='开关', width=200, height=200,
                         elements=[symbol], resources=[])
        check.validate(dict(layered, componentTemplates=[component]))
        for invalid in [dict(component, elements=layered['elements']), dict(component, drawingLayers=[base])]:
            self.assertFalse(check.is_valid(dict(layered, componentTemplates=[invalid])))

    def test_wire_anchor_shape_is_optional_and_exclusive(self):
        check = validator('screens/v1/scene.schema.json')
        wire = dict(id='lead', kind='wire', x=100, y=100, width=1, height=40,
                    rotation=0, layer=1, templateVersion=1, stroke='#475569', fill='none',
                    strokeWidth=2, text='', points=[dict(x=0, y=0), dict(x=0, y=40)])
        bus = dict(wire, id='bus', kind='busbar', x=50, y=96, width=200, height=8)
        breaker = dict(wire, id='device', kind='breaker', x=80, y=140, width=40, height=60)
        del bus['points'], breaker['points']
        scene = dict(schemaVersion=1, projectId='p', screenId='s', name='主接线',
                     width=800, height=480, background='#ffffff', gridSize=20,
                     elements=[wire, bus, breaker], resources=[])
        check.validate(scene)
        wire.update(startAnchor=dict(elementId='bus', busRatio=0.25), endAnchor=dict(elementId='device', terminal=1))
        check.validate(scene)
        for change in [dict(rotation=90), dict(startAnchor=dict(elementId='bus', busRatio=1.5)),
                       dict(endAnchor=dict(elementId='device', terminal=1, busRatio=0)),
                       dict(endAnchor=dict(elementId='device', terminal=-1))]:
            self.assertFalse(check.is_valid(dict(scene, elements=[dict(wire, **change), bus, breaker])))
        bus.update(startAnchor=wire['startAnchor'])
        self.assertFalse(check.is_valid(scene))

    def test_junction_uses_single_shared_center_without_new_reference_fields(self):
        check = validator('screens/v1/scene.schema.json')
        catalog = json.loads((CONTRACTS / 'screens/v1/terminals.json').read_text())
        self.assertEqual(catalog['terminals']['junction'], {'1': [0.5, 0.5]})
        joint = dict(id='joint', kind='junction', x=95, y=95, width=10, height=10,
                     rotation=45, layer=10000, templateVersion=1, stroke='#475569',
                     fill='#475569', strokeWidth=2, text='')
        center = dict(elementId='joint', terminal=1)
        origin = dict(x=0, y=0)
        wire = dict(joint, kind='wire', x=100, y=100, width=40, height=1, rotation=0, fill='none')
        left = dict(wire, id='left', layer=1, endAnchor=center, points=[dict(x=-40, y=0), origin])
        right = dict(wire, id='right', layer=2, startAnchor=center, points=[origin, dict(x=40, y=0)])
        down = dict(wire, id='down', layer=3, width=1, height=40, startAnchor=center, points=[origin, dict(x=0, y=40)])
        scene = dict(schemaVersion=1, projectId='p', screenId='s', name='分支接线',
                     width=800, height=480, background='#ffffff', gridSize=20,
                     elements=[left, right, down, joint], resources=[])
        check.validate(scene)
        component = dict(schemaVersion=1, id='branch', name='分支', width=200, height=200,
                         elements=scene['elements'], resources=[])
        check.validate(dict(scene, componentTemplates=[component]))
        for change in [dict(terminal=1), dict(startAnchor=center), dict(endAnchor=center), dict(points=[origin, origin])]:
            self.assertFalse(check.is_valid(dict(scene, elements=[left, right, down, dict(joint, **change)])))

    def test_sample_and_provenance(self):
        scene = json.loads((CONTRACTS / 'screens/v1/examples/collector-32.scene.json').read_text())
        check = validator('screens/v1/scene.schema.json')
        check.validate(scene)
        scene['drawingLayers'] = [dict(id='base', name='默认层', locked=False, hidden=False),
                                  dict(id='devices', name='设备', locked=True, hidden=True)]
        scene['elements'][0]['drawingLayerId'] = 'devices'
        check.validate(scene)
        self.assertEqual(len(scene['collector']['devices']), 32)
        invalid = copy.deepcopy(scene)
        invalid['collector']['generation']['rows'][0]['notApplicable'] = ['invented']
        self.assertFalse(check.is_valid(invalid))
        rule = dict(match='any', conditions=[dict(source='trip', op='eq', value='on')],
                    effect='highlight', color='#cccc22', text='')
        scene['elements'][0]['displayRules'] = [rule]
        self.assertFalse(check.is_valid(scene))

    def test_subscription_caps_and_unavailable_state(self):
        check = validator('screens/v1/subscription.schema.json')
        message = dict(schemaVersion=1, messageType='ScreenSnapshot', sequence='1', projectId='p',
                       screenId='s', revisionId='r', rowVersion='1', deviceKey='device',
                       points=[dict(nodeId='n', pointId=f'p-{i}', availability='unavailable', state=None) for i in range(288)])
        check.validate(message)
        message['points'].append(message['points'][0])
        self.assertFalse(check.is_valid(message))
        message['deviceKey'] = ''
        message['points'] = message['points'][:257]
        self.assertFalse(check.is_valid(message))
        message['points'].pop()
        check.validate(message)
        message['points'] = []
        message['messageType'] = 'ScreenDelta'
        check.validate(message)  # Authorized empty heartbeat.
        message['sequence'] = '0'
        self.assertFalse(check.is_valid(message))

    def test_double_point_quality_and_missing_source_time(self):
        check = validator('screens/v1/subscription.schema.json')
        point = dict(pointId='p', bindingId='b', channelId='c', sourceGeneration='1',
                     value=dict(kind='doublePoint', value='intermediate'),
                     quality=dict(validity='bad', freshness='stale', test=False, substituted=False, raw=None),
                     sourceTime=None, receivedTime=dict(seconds='1', nanos=0))
        state = dict(schemaVersion=1, projectId='p', nodeId='n', instanceId='i', configRevision='r',
                     streamId='stream', sessionEpoch='1', availability='stale', point=point)
        message = dict(schemaVersion=1, messageType='ScreenSnapshot', sequence='1', projectId='p', screenId='s',
                       revisionId='r', rowVersion='1', deviceKey='device',
                       points=[dict(nodeId='n', pointId='p', availability='stale', state=state)])
        check.validate(message)
        message['points'][0]['availability'] = 'unavailable'
        self.assertFalse(check.is_valid(message))

    def test_screen_coverage_without_a_point_set_cursor(self):
        check = validator('screens/v1/subscription.schema.json')
        coverage = dict(schemaVersion=1, catalogSha256='a' * 64, bindingId='b', channelId='c',
                        streamTrusted=True, pointAvailability='missingFirstValue', baselineSequence='2')
        item = dict(nodeId='n', pointId='p', availability='unavailable', state=None,
                    coverage=coverage, configRevision='r')
        message = dict(schemaVersion=1, messageType='ScreenSnapshot', sequence='1', projectId='p',
                       screenId='s', revisionId='r', rowVersion='1', deviceKey='', points=[item])
        check.validate(message)
        del item['configRevision']
        self.assertFalse(check.is_valid(message))


if __name__ == '__main__':
    unittest.main()
