import json,subprocess
from pathlib import Path
import jsonschema
base=Path('.build/chaoyang-fix-20261127');store={}
for p in Path('contracts').rglob('*.schema.json'):
 s=json.load(p.open())
 if '$id' in s:store[s['$id']]=s
s=json.load(open('contracts/project/engineering/v1/point-file-check.schema.json'));v=jsonschema.Draft202012Validator(s['$defs']['response'],resolver=jsonschema.RefResolver.from_schema(s,store=store))
for mode in ['default','reviewed','units-only']:
 file=json.load((base/'results'/f'{"default" if mode=="default" else "reviewed"}-auxiliary.json').open())['setup']['sources'][0]['files'][0]
 if mode=='units-only':
  for r in file['sheetReviews']:r.pop('address',None)
 out=subprocess.run([str(base/'checker')],input=json.dumps({'file':file,'channelId':'channel-1'}),text=True,capture_output=True,check=True);response=json.loads(out.stdout);response.update(schemaVersion='1',projectId='chaoyang-isolated')
 errors=list(v.iter_errors(response));print(mode,'schemaErrors',len(errors))
 for e in errors[:3]:print(list(e.path),e.message[:200])
 (base/f'check-{mode}.json').write_text(json.dumps(response,ensure_ascii=False,indent=2))
 if errors:raise SystemExit(1)
