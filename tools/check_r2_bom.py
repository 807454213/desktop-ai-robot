"""Join the frozen R2 production CSVs to the original order ledger and December 25 additions.

Run without flags for a read-only check. --write updates procurement CSVs only.
"""
from collections import Counter
from pathlib import Path
from zipfile import ZipFile
import argparse
import csv
import io
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
BUY = ROOT / 'procurement'
PROD = ROOT / 'pcb/生产/R2'
SELECTIONS = {'R31': 39, 'R86': 28, 'R32': 23}
NEW = {'U3': 'TPS61022RWUR', 'C58': 'GRM1885C1H102JA01D'}
NOTES = {
    'U3': 'VQFN-7，严禁用旧 SY7072AABC。手焊核对 1 脚',
    'R31': '47 kΩ，旧 316 kΩ 留备', 'R32': '10 kΩ，旧位 100 kΩ 留备',
    'R86': '27 kΩ，另给 R11 保留 1 颗', 'C58': '1 nF C0G，跨 V5S 与 FB_5V',
    'U6': 'DCUR 封装，检查相邻焊盘阻焊桥', 'J8': '仅装排针，跳帽留备，默认开路',
    'SW1': '面板安装，核对中位断开、三档保持及附件',
    'U7': '先测两档限流，断电恢复 J8 开路后再装 U1',
    'U1': 'U7 限流合格后装，检查 6 个散热孔的半塞油',
    'J4': '1 负、2 T、3 正，首板勿接电池', 'J2': '相机触点面与 1 脚未确认前不接',
    'R50': '核 0 Ω 跳线载流能力', 'LED1': '核对红色 LED 极性',
}


def ledger():
    with ZipFile(BUY/'F2R-实购BOM与缺件核对-20261224.xlsx') as z:
        strings = [''.join(c.itertext()) for c in ET.fromstring(z.read('xl/sharedStrings.xml'))]
        sheets = ET.fromstring(z.read('xl/workbook.xml')).findall('.//{*}sheet')
        index, = [i for i, s in enumerate(sheets, 1) if s.get('name') == '板料实购']
        sheet = ET.fromstring(z.read(f'xl/worksheets/sheet{index}.xml'))
    cells = {}
    for c in sheet.findall('.//{*}c'):
        v = c.findtext('{*}v', '')
        cells[c.get('r')] = strings[int(v)] if c.get('t') == 's' else v
    assert cells['D5'] == '实购型号或选项' and cells['F5'] == '实购量'
    stock, refs = {}, {}
    for n in range(6, 68):
        stock[n] = (' '.join(cells[f'D{n}'].split()), int(cells[f'F{n}']))
        for i, col in enumerate('KL', 1):
            for ref in cells[f'{col}{n}'].split(','):
                ref = ref.strip()
                if ref in ('—', '备用'):
                    continue
                assert (i, ref) not in refs
                refs[i, ref] = n
    assert len(refs) == 138
    return stock, refs


def read(path):
    with path.open(encoding='utf-8-sig', newline='') as f:
        return list(csv.DictReader(f))


def format_csv(rows):
    out = io.StringIO()
    writer = csv.DictWriter(out, fieldnames=rows[0].keys(), lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
    return out.getvalue()


def reconcile(write):
    stock, mapping = ledger()
    demand = Counter()
    combined, outputs = [], {}
    supplements = {r['位号']:r for r in read(BUY/'P02E-补料清单.csv') if r['处理']=='已补购'}
    assert set(supplements) == set(NEW)
    for i, old, total in ((1, 'P01', 62), (2, 'P02E', 78)):
        tag = f'P0{i}R2'
        design = {}
        for line in read(PROD/f'{tag}-BOM.csv'):
            refs = [s.strip() for s in line['Designator'].split(',')]
            assert len(refs) == int(line['Quantity'])
            for ref in refs:
                assert ref not in design, ref
                design[ref] = line
        source = BUY/f'装配逐位-{old}.csv'
        rows = read(source)
        assert len(rows) == len(design) == total and {r['位号'] for r in rows} == set(design)
        for row in rows:
            ref = row['位号']
            part = design[ref]
            for x,y in (('设计料号','Manufacturer Part'), ('封装','Footprint'), ('值','Value')):
                assert row[x] == part[y], (tag,ref,x)
            if i == 2 and ref in NEW:
                actual = NEW[ref]
                assert actual == row['设计料号'] and actual in supplements[ref]['型号或规格']
                origin = '12月25日补购'
                row['来源'] = '已补购'
            else:
                n = SELECTIONS[ref] if i == 2 and ref in SELECTIONS else mapping[i,ref]
                actual = stock[n][0]
                origin = f'板料实购第{n}行'
                demand[n] += 1
            row['单台采购型号'] = actual
            row['板'] = tag
            combined.append({'板':tag,'位号':ref,'数量':1,'设计值':row['值'] or part['Comment'],
                             '实购型号或选项':actual,'封装':row['封装'],'装配提示':NOTES.get(ref,''),
                             '来源':origin,'设计料号':row['设计料号'],'引脚':row['引脚']})
        outputs[source] = rows
    assert sum(demand.values()) == 138
    assert demand[48] == 11 and demand[28] == 2 and demand[23] == 16 and demand[39] == 7
    assert all(qty <= stock[n][1] for n,qty in demand.items())
    assert not demand[8] and not demand[37] and demand[36] == 2
    assert len(combined) == 140 and len({r['实购型号或选项'] for r in combined}) == 61
    outputs[BUY/'R2-单台实装BOM.csv'] = combined
    for path, items in outputs.items():
        if write:
            path.write_text(format_csv(items), encoding='utf-8-sig', newline='')
        assert read(path) == [{k:str(v) for k,v in r.items()} for r in items], path
    print('PASS R2 BOM: P01R2 62 + P02R2 78 = 140 positions including SW1; 61 selections; J8 cap excluded.')
    print('Order coverage OK. Incoming inspection and physical fit still required.')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write',action='store_true')
    reconcile(parser.parse_args().write)
