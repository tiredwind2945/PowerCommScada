"""Generate small synthetic OOXML parser fixtures; no station data is copied."""
from pathlib import Path
from xml.sax.saxutils import escape
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).parent
NS = 'http://schemas.openxmlformats.org/spreadsheetml/2006/main'
REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'


def workbook(name, sheets):
    with ZipFile(ROOT / name, 'w', ZIP_DEFLATED) as archive:
        archive.writestr('[Content_Types].xml', '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Default Extension="xml" ContentType="application/xml"/>'
            '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
            + ''.join(f'<Override PartName="/xl/worksheets/sheet{i}.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>' for i in range(1, len(sheets) + 1)) + '</Types>')
        archive.writestr('_rels/.rels', f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}/officeDocument" Target="xl/workbook.xml"/></Relationships>')
        archive.writestr('xl/workbook.xml', f'<workbook xmlns="{NS}" xmlns:r="{REL}"><sheets>' + ''.join(f'<sheet name="{escape(title)}" sheetId="{i}" r:id="rId{i}"/>' for i, (title, _) in enumerate(sheets, 1)) + '</sheets></workbook>')
        archive.writestr('xl/_rels/workbook.xml.rels', '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">' + ''.join(f'<Relationship Id="rId{i}" Type="{REL}/worksheet" Target="worksheets/sheet{i}.xml"/>' for i in range(1, len(sheets) + 1)) + '</Relationships>')
        for index, (_, rows) in enumerate(sheets, 1):
            width = max(map(len, rows))
            data = []
            for row_index, values in enumerate(rows, 1):
                cells = []
                for column, value in enumerate(values):
                    ref = f'{chr(65 + column)}{row_index}'
                    if isinstance(value, int):
                        cells.append(f'<c r="{ref}"><v>{value}</v></c>')
                    else:
                        cells.append(f'<c r="{ref}" t="inlineStr"><is><t xml:space="preserve">{escape(str(value))}</t></is></c>')
                data.append(f'<row r="{row_index}">{"".join(cells)}</row>')
            archive.writestr(f'xl/worksheets/sheet{index}.xml', f'<worksheet xmlns="{NS}"><dimension ref="A1:{chr(64 + width)}{len(rows)}"/><sheetData>{"".join(data)}</sheetData></worksheet>')


basic_sheets = [
    ('遥信', [['Synthetic fixture title'], ['点号', '遥 信\n描 述', '备注'],
              [1, '温湿度传感器1_室内_通信中断', '0正常、1中断'], [3, '风机1_室内_工作状态', '0停机、1运行'], [4, '备用', '']]),
    ('遥测', [['点号', '遥测描述', '备注（单位）', '备注'],
              [1, '温湿度传感器1_室内_温度', '℃', '值来自设备'], [2, '温湿度传感器1_室内_湿度', '%', ''], [3, '水位传感器1_室内_水位值', 'mm', '']]),
    ('遥控', [['点号', '遥控描述'], [1, '风机1_室内_开机']]),
    ('遥调（备）', [['点号', '遥调描述'], [1, '空调1_室内_温度设定']]),
]
workbook('basic-point-number-headers.xlsx', basic_sheets)
continuous_sheets = [(title, [list(row) for row in rows]) for title, rows in basic_sheets]
continuous_sheets[0][1][3][0] = 2
continuous_sheets[0][1][4][0] = 3
workbook('basic-point-number-continuous.xlsx', continuous_sheets)
workbook('basic-point-number-zero.xlsx', [
    ('遥信', [['序号', '点号', '名称'], [0, 0, '风机1_运行状态'],
              [1, 1, '风机1_故障状态'], [2, 2, '风机1_通信中断']]),
    ('遥测', [['点号', '遥测描述', '单位'], [0, '温度传感器1_温度', '℃'],
              [1, '温度传感器1_湿度', '%']]),
])
workbook('basic-no-ordinal-headers.xlsx', [
    ('遥信', [['名称', '备注'], ['风机1_运行状态', '仅供核对']]),
    ('遥测', [['IOA', '点位描述', '工程单位'], [30000, '温度传感器1_温度', '℃']]),
])
workbook('basic-name-only.xlsx', [('遥信', [['名称'], ['风机1_运行状态'], ['风机1_故障状态']])])
workbook('monitor-point-headers.xlsx', [
    ('遥信', [['监控量名称', '监控量类型', '设备名称', '上报名称', '104 信息对象地址'],
              ['进线门磁状态', '遥信', 'IO-1', '状态', 7],
              ['风机运行状态', '遥信', 'IO-1', '运行', 9]]),
    ('遥测', [['采集点表'], ['设备名称', '监控量\n名称', '监控量类型', '104信息体地址', '上报名称'],
              ['东侧温湿度', '东侧温度', '遥测', 16385, '温度'],
              ['东侧温湿度', '东侧湿度', '遥测', 16387, '湿度']]),
])
