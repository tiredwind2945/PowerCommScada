"""Deployment-owned storage selection. Uploaded paths never select a runtime."""
import copy
import hashlib
import os
from pathlib import Path
import re
import shlex

from instance_backup import BackupError, check_control, decode, encode, open_regular, private_directory, sync_directory
from instance_storage import GenerationStore
from instance_tasks import atomic, identifier
import runtime


def directory(record):
    data = Path(record['dataDir'])
    return data.parent / ('.'+data.name+'-generations')


def read_private(path, maximum=2*1024**2):
    with open_regular(path) as (stream, info):
        if info.st_uid != os.geteuid() or info.st_mode & 0o077 or info.st_size > maximum:
            raise BackupError('RECOVERY_BINDING_FILE_INVALID')
        return stream.read(maximum+1)


def selected_business(record):
    config = runtime.configuration(record, 'Scada')
    if config.get('businessPresentation'):
        return config['businessPresentation']
    selection = config.get('businessSelection', {})
    if selection.get('directory'):
        path = Path(selection['directory'])/'state.json'
        if path.exists():
            value = decode(read_private(path))
            business = value.get('business')
            if business not in {'forward', 'auxiliary', 'central', ''}:
                raise BackupError('RECOVERY_BUSINESS_INVALID')
            return business or 'unconfigured'
    return 'unconfigured'


def target_binding(record):
    """Fresh target deployment/config/credentials/selection evidence for CAS."""
    selected = resolve(record)
    value = {'record': record, 'selected': selected,
             'business': selected_business(selected),
             'startup': {component: runtime.maintenance_startup_binding(selected, component)
                         for component in selected['components']}}
    selection = runtime.configuration(selected, 'Scada').get('businessSelection', {})
    if selection.get('directory'):
        selection_state = Path(selection['directory'])/'state.json'
        value['selectionSha256'] = (hashlib.sha256(read_private(selection_state)).hexdigest()
                                    if selection_state.exists() else None)
    state = directory(record)/'current.json'
    if state.exists():
        value['storage'] = decode(read_private(state))
    return hashlib.sha256(encode(value)).hexdigest()


def save_binding(record, selected, generation_id, *, business, instance_id, identity_domain, mode, control):
    check_control(control); identifier(generation_id)
    root = private_directory(directory(record))
    files = {}
    for path in selected['configRefs'].values():
        files[path] = hashlib.sha256(read_private(Path(path))).hexdigest()
    config = runtime.configuration(selected, 'Scada')
    value = {'schemaVersion': 1, 'deploymentSha256': hashlib.sha256(encode(record)).hexdigest(),
             'generationId': generation_id, 'mode': mode, 'record': selected, 'files': files,
             'startup': {component: runtime.maintenance_startup_binding(selected, component)
                         for component in selected['components']}}
    content = encode(value)
    binding = root/(generation_id+'.json')
    with binding.open('xb') as stream:
        binding.chmod(0o600);stream.write(content);stream.flush();os.fsync(stream.fileno())
    sync_directory(root);check_control(control)
    return {'id': generation_id, 'database': {'driver': 'mysql', 'binding': config['identity']['mysql']['databaseName']},
            'dataDirectory': selected['dataDir'], 'business': business, 'instanceId': instance_id,
            'identityDomainId': identity_domain, 'digest': hashlib.sha256(content).hexdigest()}


def resolve(record):
    """Resolve once under the runtime lock before preparing any component."""
    if record.get('schemaVersion') in {4, 5}:
        raise BackupError('SQLITE_INSTANCE_REQUIRES_ITS_OWN_BACKUP_AND_RECOVERY_WORKFLOW')
    root = directory(record)
    if not root.exists() and not root.is_symlink():
        return record
    private_directory(root)
    # An incomplete first initialization is not an instruction to fall back.
    state = GenerationStore(root).read(control=lambda: True)
    if record['mode'] != 'user' or state['phase'] not in {'active', 'pending_activation'}:
        raise BackupError('RECOVERY_STORAGE_RECONCILIATION_REQUIRED')
    descriptor = state['active']
    content = read_private(root/(identifier(descriptor['id'])+'.json'))
    if hashlib.sha256(content).hexdigest() != descriptor['digest']:
        raise BackupError('RECOVERY_BINDING_DIGEST_MISMATCH')
    value = decode(content)
    if (set(value) != {'schemaVersion', 'deploymentSha256', 'generationId', 'mode', 'record', 'files', 'startup'}
            or value['schemaVersion'] != 1 or value['generationId'] != descriptor['id']
            or value['deploymentSha256'] != hashlib.sha256(encode(record)).hexdigest()
            or value['mode'] != ('review' if state['phase'] == 'pending_activation' else 'original')):
        raise BackupError('RECOVERY_BINDING_INVALID')
    selected = value['record']
    expected = dict(record)
    if value['mode'] == 'review':
        generation = root/descriptor['id']
        expected.update(dataDir=str(generation/'data'), configDir=str(generation/'config'), components=['Scada'],
                        configRefs={'scada': str(generation/'config/scada/server.json'),
                                    'scadaSecrets': str(generation/'config/scada/secrets.env')})
    if selected != expected or descriptor['dataDirectory'] != selected['dataDir']:
        raise BackupError('RECOVERY_BINDING_INVALID')
    if set(value['files']) != set(selected['configRefs'].values()):
        raise BackupError('RECOVERY_BINDING_INVALID')
    for name, digest in value['files'].items():
        if hashlib.sha256(read_private(Path(name))).hexdigest() != digest:
            raise BackupError('RECOVERY_CONFIGURATION_CHANGED')
    if value['startup'] != {component: runtime.maintenance_startup_binding(selected, component)
                            for component in selected['components']}:
        raise BackupError('RECOVERY_CONFIGURATION_CHANGED')
    config = runtime.configuration(selected, 'Scada')
    if config['identity']['mysql']['databaseName'] != descriptor['database']['binding']:
        raise BackupError('RECOVERY_BINDING_INVALID')
    if value['mode'] == 'review':
        review = config.get('recoveryReview', {})
        if (review != {'generationId': descriptor['id'], 'requestId': state['operationId']}
                or config.get('businessPresentation') != descriptor['business']
                or config['identity'].get('bootstrapDefaultAdministrator') is not False
                or config.get('forwardIngress', {}).get('enabled') is not False
                or config.get('control', {}).get('enabled') is not False):
            raise BackupError('RECOVERY_REVIEW_CONFIGURATION_INVALID')
    return selected


def initialize_original(record, *, identity_domain, control, maintenance):
    root = directory(record)
    if root.exists() or root.is_symlink():
        # Includes retained rollback: no silent overwrite or cleanup.
        raise BackupError('RECOVERY_STORAGE_ALREADY_INITIALIZED')
    check_control(control);check_control(maintenance)
    root.mkdir(mode=0o700);sync_directory(root.parent)
    config = runtime.configuration(record, 'Scada')
    instance = config.get('businessSelection', {}).get('instanceId')
    if not instance:
        raise BackupError('RECOVERY_TARGET_INSTANCE_REQUIRED')
    descriptor = save_binding(record, record, 'original', business=selected_business(record),
                              instance_id=instance, identity_domain=identity_domain, mode='original', control=control)
    return GenerationStore(root).initialize(descriptor, control=control, maintenance=maintenance)


def prepare_review_binding(record, generation_id, request_id, host_root, metadata, installation, review_password, *, control):
    """Keep all recovered files quarantined. Bind only identity to the new DB."""
    check_control(control);identifier(generation_id);identifier(request_id)
    root = private_directory(directory(record)/generation_id)
    config = runtime.configuration(record, 'Scada')
    if not re.fullmatch(r'powercomm_restore_[a-f0-9]{32}', installation.get('database', '')):
        raise BackupError('RECOVERY_NATIVE_RECEIPT_INVALID')
    if not re.fullmatch(r'pc_review_[a-f0-9]{20}', installation.get('reviewUsername', '')):
        raise BackupError('RECOVERY_REVIEW_ACCOUNT_REQUIRED')
    peppers = decode(read_private(Path(host_root)/'credentials/password-peppers'))
    if (set(peppers) != {'schemaVersion', 'values'} or peppers['schemaVersion'] != 1
            or not isinstance(peppers['values'], dict) or not peppers['values']):
        raise BackupError('RECOVERY_ACCOUNT_DEPENDENCY_INVALID')
    values = {'POWERCOMM_RECOVERY_REVIEW_DB_PASSWORD': review_password}
    refs = {}
    for index, (stable, secret) in enumerate(sorted(peppers['values'].items())):
        if (not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._:-]{0,127}', stable)
                or not isinstance(secret, str) or not secret or any(ord(c)<32 for c in secret)):
            raise BackupError('RECOVERY_ACCOUNT_DEPENDENCY_INVALID')
        name = f'POWERCOMM_RECOVERY_PEPPER_{index}'
        refs[stable] = 'env:'+name;values[name] = secret
    identity = copy.deepcopy(config['identity'])
    identity.update(enabled=True, bootstrapDefaultAdministrator=False, passwordPepperSecretRefs=refs)
    identity.pop('bootstrapInitialPasswordSecretRef', None)
    identity['mysql'].update(databaseName=installation['database'], username=installation['reviewUsername'],
                             passwordSecretRef='env:POWERCOMM_RECOVERY_REVIEW_DB_PASSWORD', allowEmptyPassword=False)
    review = {'schemaVersion': 1, 'http': config['http'], 'identity': identity,
              'businessPresentation': metadata['business'], 'forwardIngress': {'enabled': False},
              'control': {'enabled': False}, 'recoveryReview': {'generationId': generation_id, 'requestId': request_id}}
    for path in ('config', 'config/scada', 'data', 'data/scada'):
        (root/path).mkdir(mode=0o700)
    atomic(root/'config/scada/server.json', review)
    with (root/'config/scada/secrets.env').open('x') as stream:
        os.chmod(stream.name, 0o600)
        for key, value in values.items():
            stream.write(key+'='+shlex.quote(value)+'\n')
        stream.flush();os.fsync(stream.fileno())
    for path in ('config/scada', 'config', 'data/scada', 'data', '.'):
        sync_directory(root/path)
    selected = {**record, 'components': ['Scada'], 'dataDir': str(root/'data'), 'configDir': str(root/'config'),
                'configRefs': {'scada': str(root/'config/scada/server.json'),
                               'scadaSecrets': str(root/'config/scada/secrets.env')}}
    return save_binding(record, selected, generation_id, business=metadata['business'],
                        instance_id=metadata['sourceInstanceId'], identity_domain=metadata['identityDomainId'],
                        mode='review', control=control)
