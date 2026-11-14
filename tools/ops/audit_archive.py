#!/usr/bin/env python3
"""Bounded MySQL audit export and offline integrity verification; never deletes records.
Export requires an operator-owned mysql defaults file and an audit-reader database account.
A manifest digest pinned outside the database detects replacement; this is not DBA-proof storage.
"""
import argparse, datetime, hashlib, json, os, pathlib, re, subprocess, sys, tempfile, time, io
MAX_BYTES = 16 * 1024 * 1024
MAX_RECORDS = 1000
ID = re.compile(r'^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$')
HEX = re.compile(r'^[a-f0-9]{64}$')
_SCRIPT_PATH = pathlib.Path(__file__).resolve()
SCHEMA_PATH = _SCRIPT_PATH.parent / 'audit-event.schema.json'
if not SCHEMA_PATH.is_file():
    SCHEMA_PATH = _SCRIPT_PATH.parents[2] / 'contracts/audit/v1/audit-event.schema.json'
AUDIT_SCHEMA = json.loads(SCHEMA_PATH.read_text(encoding='utf-8'))

def contract_valid(value, rule):
    """Validate the closed audit-contract subset without a third-party runtime."""
    if 'anyOf' in rule:
        if not any(contract_matches(value, candidate) for candidate in rule['anyOf']):
            raise ValueError('audit contract alternatives rejected')
        return
    if 'const' in rule and (type(value) is not type(rule['const']) or value != rule['const']):
        raise ValueError('audit contract constant mismatch')
    if 'enum' in rule and (type(value) is not str or value not in rule['enum']):
        raise ValueError('audit contract enum rejected')
    kind = rule.get('type')
    if kind == 'object':
        properties = rule.get('properties', {})
        if not isinstance(value, dict) or not set(rule.get('required', [])) <= set(value):
            raise ValueError('audit contract object rejected')
        if rule.get('additionalProperties') is False and not set(value) <= set(properties):
            raise ValueError('unsafe details or unknown audit field')
        for key, item in value.items(): contract_valid(item, properties[key])
    elif kind == 'string':
        if not isinstance(value, str) or not rule.get('minLength', 0) <= len(value) <= rule.get('maxLength', 256):
            raise ValueError('audit contract text limit')
        if 'pattern' in rule:
            pattern=rule['pattern']; match=re.search(pattern, value)
            if match is None or pattern.startswith('^') and pattern.endswith('$') and match.end()!=len(value):
                raise ValueError('audit contract text rejected')
        if rule.get('x-nonblank') and not value.strip(): raise ValueError('blank audit text')
        if rule.get('x-uint64'): integer(value)
        if rule.get('format') == 'date-time':
            if not value.endswith('Z'): raise ValueError('audit timestamp must be UTC')
            datetime.datetime.fromisoformat(value.replace('Z', '+00:00'))
    elif kind == 'boolean':
        if type(value) is not bool: raise ValueError('audit contract boolean rejected')
    elif kind == 'integer':
        if type(value) is not int or not rule.get('minimum', 0) <= value <= rule.get('maximum', 1000000):
            raise ValueError('audit contract integer rejected')
    elif kind == 'array':
        if not isinstance(value, list) or len(value) > rule.get('maxItems', 100):
            raise ValueError('audit contract array limit')
        if rule.get('uniqueItems') and len({canonical(item) for item in value}) != len(value):
            raise ValueError('audit contract duplicate items')
        for item in value: contract_valid(item, rule['items'])
    elif kind is not None or not ('enum' in rule or 'const' in rule):
        raise ValueError('unsupported audit contract rule')

def contract_matches(value, rule):
    try: contract_valid(value, rule); return True
    except (ValueError, TypeError, OverflowError): return False

def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':'), allow_nan=False).encode('utf-8')
def integer(text):
    if not isinstance(text,str) or not re.fullmatch(r'0|[1-9][0-9]{0,19}',text) or int(text)>2**64-1: raise ValueError('invalid integer')
    return int(text)
def record_valid(row):
    if set(row)!={'sequence','event','payloadSha256'} or integer(row['sequence'])==0: raise ValueError('invalid record')
    e=row['event']; expected={'recordType','schemaVersion','stableId','moduleId','projectId','actorId','action','subjectType','subjectId','outcome','occurredAt','context','details'}
    if not isinstance(e,dict) or set(e)!=expected or e['recordType']!='auditEvent' or e['schemaVersion']!=1: raise ValueError('invalid event')
    for key in ['stableId','moduleId','actorId','action','subjectType','subjectId']:
        if not isinstance(e[key],str) or not ID.fullmatch(e[key]): raise ValueError('invalid identity')
    if e['projectId'] and not ID.fullmatch(e['projectId']): raise ValueError('invalid project')
    if e['outcome'] not in ['success','denied','failed','conflict']: raise ValueError('invalid outcome')
    if not e['occurredAt'].endswith('Z'): raise ValueError('invalid UTC')
    datetime.datetime.fromisoformat(e['occurredAt'].replace('Z','+00:00'))
    c=e['context']; fields={'requestId','sessionId','sourceId','reasonCode','taskId','commandId','configRevision','authzVersion'}
    if not isinstance(c,dict) or set(c)!=fields: raise ValueError('invalid context')
    integer(c['authzVersion'])
    for key in fields-{'authzVersion'}:
        if not isinstance(c[key],str) or (c[key] and not ID.fullmatch(c[key])): raise ValueError('invalid context identity')
    if c['sessionId'] and not re.fullmatch(r'[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}',c['sessionId']): raise ValueError('session is not UUID')
    contract_valid(e, AUDIT_SCHEMA)
    d=e['details']
    if len(canonical(d))>8192: raise ValueError('unsafe details')
    for key, value in d.items():
        if isinstance(value, list): d[key] = sorted(value)
    payload=row['payloadSha256']
    if payload and (not HEX.fullmatch(payload) or hashlib.sha256(canonical(e)).hexdigest()!=payload): raise ValueError('event digest mismatch')
    if len(canonical(row))>16384: raise ValueError('record limit')
    return row

def capture(rows, destination, through, project='', captured=None, after=0, has_more=False):
    if len(rows)>MAX_RECORDS: raise ValueError('record limit exceeded; narrow the project/time archive window')
    stable=set(); previous=after; parts=[]; legacy=0
    for row in rows:
        record_valid(row); sequence=integer(row['sequence'])
        if sequence<=previous or sequence>through or row['event']['stableId'] in stable: raise ValueError('sequence/identity overlap')
        if project and row['event']['projectId']!=project: raise ValueError('project mismatch')
        previous=sequence;stable.add(row['event']['stableId']);legacy+=not bool(row['payloadSha256']);parts.append(canonical(row)+b'\n')
    payload=b''.join(parts)
    if len(payload)>MAX_BYTES: raise ValueError('byte limit exceeded')
    destination=pathlib.Path(destination);destination.mkdir(mode=0o700,parents=True,exist_ok=False)
    manifest={'schemaVersion':1,'recordCount':len(rows),'firstSequence':rows[0]['sequence'] if rows else '0','lastSequence':rows[-1]['sequence'] if rows else '0','throughSequence':str(through),'afterSequence':str(after),'nextAfter':rows[-1]['sequence'] if rows and has_more else '', 'projectId':project,'recordsSha256':hashlib.sha256(payload).hexdigest(),'legacyUnverifiedCount':legacy,'capturedAt':captured or datetime.datetime.now(datetime.timezone.utc).isoformat(timespec='milliseconds').replace('+00:00','Z')}
    (destination/'records.ndjson').write_bytes(payload);data=canonical(manifest)+b'\n';(destination/'manifest.json').write_bytes(data)
    os.chmod(destination/'records.ndjson',0o600);os.chmod(destination/'manifest.json',0o600)
    return hashlib.sha256(data).hexdigest()
def verify(directory, expected=None, previous_archive=None):
    directory=pathlib.Path(directory)
    with (directory/'manifest.json').open('rb') as stream: manifest_bytes=stream.read(8193)
    if len(manifest_bytes)>8192: raise ValueError('manifest limit')
    digest=hashlib.sha256(manifest_bytes).hexdigest()
    if expected and (not HEX.fullmatch(expected) or digest!=expected): raise ValueError('pinned manifest mismatch')
    manifest=json.loads(manifest_bytes);source=directory/'records.ndjson'
    if source.stat().st_size>MAX_BYTES: raise ValueError('archive limit')
    with source.open('rb') as stream: data=stream.read(MAX_BYTES+1)
    if len(data)>MAX_BYTES: raise ValueError('archive limit')
    if hashlib.sha256(data).hexdigest()!=manifest['recordsSha256']: raise ValueError('archive digest mismatch')
    rows=[]
    stream=io.BytesIO(data)
    while True:
        line=stream.readline(16385)
        if not line: break
        if len(line)>16384 or not line.strip() or len(rows)>=MAX_RECORDS: raise ValueError('NDJSON record/count limit')
        rows.append(json.loads(line))
    if len(rows)>MAX_RECORDS or manifest['recordCount']!=len(rows) or integer(manifest['throughSequence'])<integer(manifest['lastSequence']): raise ValueError('manifest count/range mismatch')
    previous=integer(manifest['afterSequence']);stable=set();legacy=0
    if previous_archive:
        previous_result=verify(previous_archive)
        with (pathlib.Path(previous_archive)/'manifest.json').open('rb') as stream: prior=json.loads(stream.read(8193))
        if prior['throughSequence']!=manifest['throughSequence'] or prior['projectId']!=manifest['projectId'] or not prior['nextAfter'] or prior['nextAfter']!=manifest['afterSequence']: raise ValueError('archive continuation mismatch')
    for row in rows:
        record_valid(row);number=integer(row['sequence'])
        if number<=previous or number>integer(manifest['throughSequence']) or row['event']['stableId'] in stable: raise ValueError('archive overlap')
        if manifest['projectId'] and row['event']['projectId']!=manifest['projectId']: raise ValueError('archive project mismatch')
        previous=number;stable.add(row['event']['stableId']);legacy+=not bool(row['payloadSha256'])
    if manifest['firstSequence']!=(rows[0]['sequence'] if rows else '0') or manifest['lastSequence']!=(rows[-1]['sequence'] if rows else '0') or legacy!=manifest['legacyUnverifiedCount']: raise ValueError('manifest boundary mismatch')
    if manifest['nextAfter'] and (not rows or manifest['nextAfter']!=manifest['lastSequence']): raise ValueError('invalid continuation')
    return {'recordCount':len(rows),'legacyUnverifiedCount':legacy,'manifestSha256':digest,'nextAfter':manifest['nextAfter'],'capturedThrough':manifest['throughSequence']}
def mysql_export(args):
    if not re.fullmatch(r'[A-Za-z0-9_]{1,64}',args.database) or args.project and not ID.fullmatch(args.project): raise ValueError('invalid target')
    defaults=pathlib.Path(args.defaults_file)
    if defaults.stat().st_mode&0o077: raise ValueError('mysql defaults file must be owner-only')
    filter_sql=" WHERE project_id='"+args.project+"'" if args.project else ''
    command=['mysql','--defaults-extra-file='+str(defaults),'--batch','--raw','--skip-column-names',args.database]
    def query(sql):
        with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:
            process=subprocess.Popen(command+['--execute',sql],stdout=output,stderr=errors)
            deadline=time.monotonic()+30
            while process.poll() is None:
                if time.monotonic()>deadline or os.fstat(output.fileno()).st_size>MAX_BYTES or os.fstat(errors.fileno()).st_size>8192:
                    process.kill();process.wait();raise ValueError('database bounded output/time exceeded')
                time.sleep(0.01)
            output.seek(0);data=output.read(MAX_BYTES+1)
            if process.returncode or len(data)>MAX_BYTES: raise ValueError('database export failed or exceeded byte limit')
            return data
    maximum=int(query('SELECT COALESCE(MAX(audit_sequence),0) FROM iam_administration_audit'+filter_sql).strip())
    through=maximum if args.through_sequence is None else integer(args.through_sequence)
    after=integer(args.after_sequence)
    if through>maximum or after>through: raise ValueError('archive high-water/cursor out of range')
    event="JSON_OBJECT('recordType','auditEvent','schemaVersion',1,'stableId',audit_id,'moduleId',module_id,'projectId',COALESCE(project_id,''),'actorId',actor_id,'action',action,'subjectType',subject_type,'subjectId',subject_id,'outcome',outcome,'occurredAt',CONCAT(DATE_FORMAT(occurred_at,'%Y-%m-%dT%H:%i:%s.'),LPAD(FLOOR(MICROSECOND(occurred_at)/1000),3,'0'),'Z'),'context',JSON_OBJECT('requestId',request_id,'sessionId',session_id,'sourceId',source_id,'reasonCode',reason_code,'taskId',task_id,'commandId',command_id,'configRevision',config_revision,'authzVersion',CAST(authz_version AS CHAR)),'details',detail_json)"
    where=(filter_sql+' AND ' if filter_sql else ' WHERE ')+f'audit_sequence>{after} AND audit_sequence<={through}'
    output=query("SELECT JSON_OBJECT('sequence',CAST(audit_sequence AS CHAR),'event',"+event+",'payloadSha256',COALESCE(payload_sha256,'')) FROM iam_administration_audit"+where+f' ORDER BY audit_sequence LIMIT {MAX_RECORDS+1}')
    rows=[json.loads(line) for line in output.splitlines() if line]
    more=len(rows)>MAX_RECORDS;rows=rows[:MAX_RECORDS]
    digest=capture(rows,args.output,through,args.project,after=after,has_more=more)
    return {'manifestSha256':digest,'recordCount':len(rows),'nextAfter':rows[-1]['sequence'] if more else '', 'capturedThrough':str(through)}
def main():
    parser=argparse.ArgumentParser(description=__doc__);sub=parser.add_subparsers(dest='mode',required=True)
    export=sub.add_parser('export');export.add_argument('--defaults-file',required=True);export.add_argument('--database',required=True);export.add_argument('--project',default='');export.add_argument('--output',required=True);export.add_argument('--after-sequence',default='0');export.add_argument('--through-sequence')
    check=sub.add_parser('verify');check.add_argument('directory');check.add_argument('--expected-manifest-sha256');check.add_argument('--previous-archive')
    args=parser.parse_args()
    try:
        result=mysql_export(args) if args.mode=='export' else verify(args.directory,args.expected_manifest_sha256,args.previous_archive)
        print(json.dumps(result));return 0
    except (ValueError,OSError,KeyError,TypeError,json.JSONDecodeError,subprocess.TimeoutExpired):
        print('Audit archive failed validation or bounded I/O; no records were deleted.',file=sys.stderr);return 2
if __name__=='__main__':sys.exit(main())
