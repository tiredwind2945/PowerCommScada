"""Add an explicit workbook content-type required by the product XLSX reader.

Workbook cells, styles and table structures are authored with Artifact Tool.
Only OPC package metadata is normalized here, without altering worksheet XML.
"""
from pathlib import Path
import zipfile
import xml.etree.ElementTree as ET

p=Path(__file__).resolve().parent/'辅控v2全设备IEC104试显点表.xlsx'
ns='http://schemas.openxmlformats.org/package/2006/content-types'
ET.register_namespace('',ns)
with zipfile.ZipFile(p) as source:
    parts={name:source.read(name) for name in source.namelist()}
types=ET.fromstring(parts['[Content_Types].xml'])
for default in types.findall('{'+ns+'}Default'):
    if default.get('Extension')=='xml':
        default.set('ContentType','application/xml')
if not any(e.get('PartName')=='/xl/workbook.xml' for e in types):
    ET.SubElement(types,'{'+ns+'}Override',{
        'PartName':'/xl/workbook.xml',
        'ContentType':'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml'})
parts['[Content_Types].xml']=ET.tostring(types,encoding='utf-8',xml_declaration=True)
tmp=p.with_suffix('.tmp.xlsx')
with zipfile.ZipFile(tmp,'w',compression=zipfile.ZIP_DEFLATED) as target:
    for name,raw in parts.items():target.writestr(name,raw)
tmp.replace(p)
print('Workbook content type normalized; worksheet bytes preserved.')
