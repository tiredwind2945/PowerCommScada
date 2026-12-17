#!/usr/bin/env python3
"""Standalone 200k import via separate synthetic XLSX files and a private runtime."""
import base64
import copy
import hashlib
from io import BytesIO
import json
import os
from pathlib import Path
import socket
import sqlite3
import subprocess
import tempfile
import time
import uuid
import zlib
from xml.sax.saxutils import escape
from zipfile import ZIP_DEFLATED, ZipFile

from local_forward_capacity import BASE, compact
from local_forward_http_integration import ORIGIN, owns_listener, stop, wait_for
from local_forward_performance import FORWARD, PLATFORM, available_port, call, hwm


def workbook(channel, rows, changed=False):
    prefix = '<row r="{n}">{cells}</row>'
    raw_rows = [prefix.format(n=1, cells=''.join(
        f'<c r="{col}1" t="inlineStr"><is><t>{name}</t></is></c>'
        for col, name in zip("ABCDE", ("name", "typeId", "ioa", "unit", "pointId"))))]
    for index in range(rows):
        n = index+2
        analog = index % 3 == 0
        suffix = '（更新）' if changed and index == 0 else ''
        name = escape(f'合成站{channel:02}_间隔{index//70:03}_站用设备通信数据_测点{index+1:05}{suffix}')
        cells = (f'<c r="A{n}" t="inlineStr"><is><t>{name}</t></is></c>'
                 f'<c r="B{n}"><v>{13 if analog else 1}</v></c><c r="C{n}"><v>{index+1}</v></c>')
        if analog:
            cells += f'<c r="D{n}" t="inlineStr"><is><t>kV</t></is></c>'
        cells += f'<c r="E{n}" t="inlineStr"><is><t>device-{channel:02}-point-{index+1:05}</t></is></c>'
        raw_rows.append(prefix.format(n=n, cells=cells))
    doc = BytesIO()
    with ZipFile(doc, 'w', ZIP_DEFLATED) as book:
        book.writestr('[Content_Types].xml',
            '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Default Extension="xml" ContentType="application/xml"/>'
            '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
            '<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/></Types>')
        book.writestr('_rels/.rels', '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/></Relationships>')
        book.writestr('xl/workbook.xml',
            '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
            'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets>'
            '<sheet name="点表" sheetId="1" r:id="rId1"/></sheets></workbook>')
        book.writestr('xl/_rels/workbook.xml.rels','<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
            '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/></Relationships>')
        book.writestr('xl/worksheets/sheet1.xml',
            f'<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><dimension ref="A1:E{rows+1}"/>'
            '<sheetData>'+''.join(raw_rows)+'</sheetData></worksheet>')
    raw = doc.getvalue()
    assert len(raw) < 2*1024*1024
    return dict(fileId=f'book-{channel:03}', name=f'采集通道-{channel:03}.xlsx', format='xlsx',
                contentBase64=base64.b64encode(raw).decode(), sha256=hashlib.sha256(raw).hexdigest(),
                sheetName='点表', headerRow=1, mapping={}, defaults={})


def density(configuration):
    normalized = {**configuration, 'channels': [
        {key:value for key,value in row.items() if key!='pointTable'} for row in configuration['channels']]}
    active = len(compact(normalized))
    archives = sum(len(compact(ch['pointTable'])) for ch in configuration['channels'])
    return dict(normalizedBytes=active, retainedSourceBytes=archives, totalLowerBoundBytes=active+archives)


def empty(channels=()):
    return dict(schemaVersion=1, channels=list(channels), points=[], destinations=[], mappings=[])


def main():
    channel_count=int(os.environ.get('FORWARD_LOCAL_IMPORT_CHANNELS','40'))
    rows=int(os.environ.get('FORWARD_LOCAL_IMPORT_ROWS','5000'))
    assert 2 <= channel_count <= 100 and 2 <= rows <= 10000 and channel_count*rows <= 200000
    with tempfile.TemporaryDirectory(prefix='forward-multichannel-import-') as root, socket.socket() as source:
        source.bind(('127.0.0.1',0)); source.listen(256)
        data=Path(root)
        port, dest_port=available_port(), available_port()
        while dest_port==port:dest_port=available_port()
        processes=[]
        with (data/'process.log').open('wb') as logfile:
            def spawn(args):
                p=subprocess.Popen(args,stdout=logfile,stderr=logfile)
                processes.append(p)
                return p
            try:
                platform=spawn([str(PLATFORM),'--forward-local','--data-dir',root,'--port',str(port),'--origin',ORIGIN])
                wait_for(lambda:owns_listener(platform.pid,port) or platform.poll() is not None)
                assert owns_listener(platform.pid,port)
                sock=data/'runtime.sock'
                forward=spawn([str(FORWARD),'--local-runtime-socket',str(sock)])
                wait_for(lambda:sock.exists() or forward.poll() is not None)
                assert forward.poll() is None
                status,response_headers,body=call(port,'POST','/api/v1/auth/login',
                    {'schemaVersion':'1','username':'admin','password':'admin123'},
                    {'Origin':ORIGIN,'Content-Type':'application/json'})
                assert status==200
                cookie=next(v.split(';',1)[0] for key,v in response_headers if key.lower()=='set-cookie' and v.split(';',1)[0].split('=',1)[1])
                headers={'Cookie':cookie,'Origin':ORIGIN,'Content-Type':'application/json','X-CSRF-Token':json.loads(body)['csrfToken']}
                def invoke(label,method,path,body=None,extra=None,allowed=(200,),quiet=False):
                    start=time.monotonic()
                    status, _, raw=call(port,method,BASE+path,body,{**headers,**(extra or {})})
                    if not quiet or status not in allowed:
                        print(json.dumps(dict(step=label,status=status,seconds=round(time.monotonic()-start,3),
                                              responseBytes=len(raw),platformHighWaterKiB=hwm(platform.pid),
                                              forwardHighWaterKiB=hwm(forward.pid))),flush=True)
                    assert status in allowed,(label,status,raw[:4200])
                    return raw
                configuration=empty()
                files={}
                begin=time.monotonic()
                for number in range(1,channel_count+1):
                    channel=dict(id=f'channel-{number:03}',name=f'合成站 {number:03}',protocol='iec104',enabled=True,
                                 address='127.0.0.1',port=source.getsockname()[1],commonAddress=number,timeZone='UTC')
                    file=workbook(number,rows)
                    parsed=json.loads(invoke(f'xlsx-{number}','POST','point-table/parse',
                      dict(schemaVersion=1,configuration=empty((channel,)),channelId=channel['id'],file=file,reimport=True,resolutions={}),
                      quiet=number not in (1,channel_count) and number%5!=0))['configuration']
                    assert len(parsed['points'])==rows and all(row['channelId']==channel['id'] for row in parsed['points'])
                    if number==2 and os.environ.get('FORWARD_LOCAL_IMPORT_MIXED_BASELINE')=='1':
                        table=parsed['channels'][0]['pointTable']
                        assert table['schemaVersion']==2
                        original=table['generated']
                        raw=zlib.decompress(base64.b64decode(original['packed'])[4:])
                        assert hashlib.sha256(raw).hexdigest()==original['sha256']
                        table.update(schemaVersion=1,generated=json.loads(raw))
                    configuration['channels']+=parsed['channels']
                    configuration['points']+=parsed['points']
                    files[channel['id']]=file['sha256']
                configuration['points'].sort(key=lambda point:point['id'])
                configuration['destinations']=[dict(id='target',name='隔离转发目标',protocol='iec104Server',enabled=True,
                    address='127.0.0.1',port=dest_port,commonAddress=1,timeZone='UTC')]
                mapping=[]
                for index,point in enumerate(configuration['points'],1):
                    mapping.append(dict(id='map-'+hashlib.sha256(point['id'].encode()).hexdigest()[:40],pointId=point['id'],
                        destinationId='target',enabled=True,address=index,typeId=point['typeId'],operation='direct',scale=1,offset=0))
                configuration['mappings']=sorted(mapping,key=lambda row:row['id'])
                print(json.dumps(dict(channels=channel_count,rows=rows,points=channel_count*rows,
                                      importSeconds=round(time.monotonic()-begin,3),**density(configuration))),flush=True)
                if configuration['channels'][0]['pointTable']['schemaVersion']==2:
                    channel=copy.deepcopy(configuration['channels'][0])
                    point_rows=[p for p in configuration['points'] if p['channelId']==channel['id']]
                    pristine=copy.deepcopy(channel['pointTable']['generated'])
                    for field,value in [('sha256','0'*64),('bytes',32*1024*1024+1),
                        ('packed',base64.b64encode(base64.b64decode(pristine['packed'])+b'trailing').decode())]:
                        channel['pointTable']['generated']={**pristine,field:value}
                        corrupt={**empty((channel,)),'points':point_rows}
                        result=json.loads(invoke('damaged-source-'+field,'POST','draft',dict(
                            schemaVersion=1,draftId=str(uuid.uuid4()),expectedGeneration='0',configuration=corrupt),allowed=(422,)))
                        assert result['code']=='SOURCE_BASELINE_INVALID'
                        assert result['configurationSaved'] is False
                elif rows>=1000 and os.environ.get('FORWARD_LOCAL_IMPORT_LEGACY_PROBE')!='1':
                    raise AssertionError('Expected a compact channel baseline from the new import implementation')
                def save_publish(config,generation):
                    draft=str(uuid.uuid4())
                    data_in=dict(schemaVersion=1,draftId=draft,expectedGeneration=str(generation),configuration=config)
                    meta=json.loads(invoke('save','POST','draft',data_in))
                    read=json.loads(invoke('draft-metadata','GET','draft?draftId='+draft))
                    assert read['draft']['sha256']==meta['draft']['sha256'] and 'configuration' not in read
                    published=json.loads(invoke('publish','POST','publish',dict(schemaVersion=1,draftId=draft)))
                    assert published['configurationSaved'] and published['sha256']==meta['draft']['sha256'] and int(published['generation'])==generation+1
                    return published
                initial=save_publish(configuration,0)
                update=workbook(1,rows,True)
                merged=json.loads(invoke('one-channel-reimport','POST','point-table/parse',dict(schemaVersion=1,
                   configuration=configuration,channelId='channel-001',file=update,reimport=True,resolutions={})))['configuration']
                assert merged['mappings']==configuration['mappings']
                assert [c for c in merged['channels'] if c['id']!='channel-001']==configuration['channels'][1:]
                before={p['id']:p for p in configuration['points']}
                after={p['id']:p for p in merged['points']}
                assert before.keys()==after.keys()
                changed=[p for k,p in after.items() if before[k]!=p]
                assert len(changed)==1 and changed[0]['channelId']=='channel-001' and changed[0]['name'].endswith('（更新）')
                del before,after,configuration
                next_revision=save_publish(merged,int(initial['generation']))
                archive=invoke('backup','GET','backup')
                zip_headers={'Content-Type':'application/zip'}
                preview=json.loads(invoke('backup-preview','POST','backup/preview',archive,{**zip_headers,'X-Forward-Backup-Preview':'summary'}))
                assert preview['sha256']==next_revision['sha256']
                assert preview['counts']==dict(channels=channel_count,points=channel_count*rows,destinations=1,mappings=channel_count*rows)
                clear=json.loads(invoke('clear-isolated','POST','apply',dict(schemaVersion=1,expectedGeneration=next_revision['generation'],configuration=empty())))
                restored=json.loads(invoke('restore','POST','backup/restore',archive,{**zip_headers,'X-Expected-Generation':clear['generation']}))
                assert restored['sha256']==next_revision['sha256']
                del archive
                current=json.loads(invoke('read-restored','GET','configuration'))['configuration']
                assert current==merged
                files['channel-001']=update['sha256']
                assert {ch['id']:ch['pointTable']['file']['sha256'] for ch in current['channels']}==files
                same=json.loads(invoke('reimport-after-restore','POST','point-table/parse',dict(schemaVersion=1,
                    configuration=current,channelId='channel-001',file=update,reimport=True,resolutions={})))['configuration']
                assert same==current
                with sqlite3.connect(f'file:{data / "forward-config.sqlite"}?mode=ro',uri=True) as db:
                    assert db.execute('SELECT COUNT(*) FROM points').fetchone()[0]==channel_count*rows
                    assert db.execute('SELECT COUNT(*) FROM mappings').fetchone()[0]==channel_count*rows
                    assert db.execute('SELECT sha256 FROM metadata').fetchone()[0]==next_revision['sha256']
                print(json.dumps(dict(result='pass',preservedMappings=channel_count*rows,changedPoints=1)),flush=True)
            except Exception:
                logfile.flush()
                print((data/'process.log').read_text(errors='replace')[-5000:],flush=True)
                raise
            finally:
                for process in reversed(processes):stop(process)


if __name__=='__main__':main()
