import base64
import csv
import hashlib
import http.cookiejar
import io
import json
from pathlib import Path
import urllib.request
import zipfile
import xml.etree.ElementTree as ET

out=Path(__file__).resolve().parent
data=json.loads((out/'point_data.json').read_text())
points=data['points']
csvfile=out/'辅控v2全设备IEC104试显点表.csv'
with csvfile.open(encoding='utf-8-sig',newline='') as stream:
    rows=list(csv.DictReader(stream))
assert len(rows)==len(points)
assert len({r['源点编码'] for r in rows})==len(rows)
assert len({r['信息体地址'] for r in rows})==len(rows)
assert all(int(r['类型标识']) in [1,13,15] for r in rows)
ns={'m':'http://schemas.openxmlformats.org/spreadsheetml/2006/main'}
xlsxfile=out/'辅控v2全设备IEC104试显点表.xlsx'
with zipfile.ZipFile(xlsxfile) as book:
    sheet_rows=[]
    for i in [1,2]:
        doc=ET.fromstring(book.read(f'xl/worksheets/sheet{i}.xml'))
        assert not doc.findall('.//m:f',ns), 'Import sheets must not contain formulas'
        sheet_rows.append(len(doc.findall('.//m:sheetData/m:row',ns))-1)
    assert sum(sheet_rows)==len(points),sheet_rows

origin='http://127.0.0.1:18080'
cookies=http.cookiejar.CookieJar()
opener=urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cookies))
csrf=None
def call(route,body=None):
    headers={'Origin':origin,'Referer':origin+'/','Accept':'application/json'}
    if csrf: headers['X-CSRF-Token']=csrf
    if body is not None:
        headers['Content-Type']='application/json'
        raw=json.dumps(body,ensure_ascii=False).encode()
    else: raw=None
    request=urllib.request.Request(origin+route,data=raw,headers=headers)
    with opener.open(request,timeout=45) as response:
        return json.load(response)

logged_in=False
try:
    session=call('/api/v1/auth/login',{'schemaVersion':'1','username':'admin','password':'admin123'})
    csrf=session['csrfToken'];logged_in=True
    listing=call('/api/v1/projects')
    project=(listing.get('projects') or listing.get('items'))[0]
    project_id=project['projectId']
    results=[]
    for file in [xlsxfile,csvfile]:
        raw=file.read_bytes()
        descriptor={'fileId':'aux-v2-all-devices-sample','name':file.name,'format':file.suffix[1:],
                    'contentBase64':base64.b64encode(raw).decode(),'sha256':hashlib.sha256(raw).hexdigest(),
                    'sheetName':'','headerRow':1,'mapping':{},'defaults':{},'autoRecognize':True,'ioaStart':1}
        body=call('/api/v1/engineering/check-point-file?projectId='+project_id,
                  {'schemaVersion':'1','projectId':project_id,'channelId':'aux-v2-sample-check','file':descriptor})
        (out/('check-'+file.suffix[1:]+'.json')).write_text(json.dumps(body,ensure_ascii=False,indent=2))
        assert body.get('valid') is True, body.get('issues')
        assert body.get('issueCount')==0,body.get('issues')
        assert body.get('generationEligible') is False
        results.append({'file':file.name,'valid':body['valid'],'issueCount':body['issueCount'],
                        'generationEligible':body['generationEligible'],'warnings':body.get('warnings',[]),
                        'sha256':descriptor['sha256']})
    assert call('/api/v1/projects')==listing,'Project list changed during read-only checks'
    result={'passed':True,'devices':len(data['devices']),'pointCount':len(points),'xlsxDataRows':sheet_rows,
            'files':results,'projectListUnchanged':True,'configurationWrites':0}
    (out/'live-check-summary.json').write_text(json.dumps(result,ensure_ascii=False,indent=2))
    print(json.dumps(result,ensure_ascii=False))
finally:
    if logged_in:
        call('/api/v1/auth/logout',{})
