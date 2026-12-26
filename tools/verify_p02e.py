"""P02E release cross-check. Run from tools with the F2R preflight dependencies.
Use python -B tools/verify_p02e.py --resistance to recompute rail estimates.
"""
import argparse
import csv
import hashlib
from pathlib import Path
from zipfile import ZipFile
from collections import Counter
import gerbonara as gn
from shapely import Point, box
import preflight_f2r as pf

ROOT = Path(__file__).resolve().parents[1]
PCB = ROOT / 'pcb'
QA = PCB / '核查/P02E'
FAB = PCB / '生产/P02E'
PROJECT = PCB / 'Desktop-AI-Robot-F2R-P02E'
NETS = {
    'U3': 'GND LX_5V V5S FB_5V BST_EN GND RUN',
    'C58': 'V5S FB_5V', 'R31': 'V5S DIV_5V', 'R86': 'DIV_5V FB_5V', 'R32': 'FB_5V GND'
}
MOVED = set('R31 R32 C17 C19 C20 U3 R35'.split())
NEW = {'R86','C58'}
NOBOM = {'JB','C39','TP1'}
def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def table(path):
    with path.open(encoding='utf-8-sig',newline='') as f:
        return list(csv.DictReader(f))

def keyed(path):
    data = table(path)
    r = {x['Designator']:x for x in data}
    assert len(r)==len(data)
    return r

def drill(z, key):
    data=gn.ExcellonFile.from_string(z.read('Drill_'+key+'.DRL').decode())
    return Counter(tuple(round(v,5) for t in obj.bounding_box(unit=gn.utils.MM) for v in t)
                   for obj in data.objects)

def gerber(z,key):
    return gn.GerberFile.from_string(z.read(next(n for n in z.namelist() if n.endswith('.'+key))).decode())

def geometry(z,old,pads):
    for name in ('NPTH_Through','PTH_Through'):
        def fixed(file):
            holes=drill(file,name)
            if name=='PTH_Through':
                holes.subtract(drill(file,'PTH_Through_Via'))
            return +holes
        assert fixed(z)==fixed(old)
    def edge(file):
        return sorted((a.x1,a.y1,a.x2,a.y2,getattr(a,'cx',None),getattr(a,'cy',None),
                       getattr(a,'clockwise',None),a.aperture.diameter) for a in gerber(file,'GKO').objects)
    assert edge(z)==edge(old)
    check_p02_lands(z,pads)

def check_p02_lands(z,pads):
    assert len(gerber(z,'GKO').objects)==8
    plate=drill(z,'PTH_Through_Via')
    top={k:gerber(z,k) for k in ('GTL','GTS','GTP')}
    for i,(x,y,b,h) in enumerate([(9.275,-4,1.15,.35),(9.125,-3.45,1.45,.20),
                                    (9.275,-2.9,1.15,.35),(7.675,-2.7,.45,.25),
                                    (7.675,-3.2,.45,.25),(7.675,-3.7,.45,.25),
                                    (7.675,-4.2,.45,.25)],1):
        for layer,ger in top.items():
            o,=[o for o in ger.objects if type(o).__name__=='Flash' and abs(o.x-x)<.001 and abs(o.y-y)<.001]
            (a,c),(d,f)=o.bounding_box(unit=gn.utils.MM)
            extra=.1 if layer=='GTS' else 0.
            assert abs(d-a-b-extra)<.001 and abs(f-c-h-extra)<.001,(i,layer)
    for ref,net,side,x,y,b,h in pads:
        if side=='3' or ref=='U1.25':continue
        x,y,b,h=map(float,(x,y,b,h))
        pad=box(x-b/2,y-h/2,x+b/2,y+h/2)
        for a,c,d,f in plate:
            assert pad.distance(Point((a+d)/2,(c+f)/2)) >= (d-a)/2+.05,ref
    print('U3 lands/mask/paste and via keep-out OK')

def verify(resistance=False):
    if not __debug__:
        raise RuntimeError('Run without -O')
    cam=pf.read(QA/'P02E-CAM.json')
    for path,h in cam['sources'].items():
        assert sha(PROJECT/path)==h,path
    for path in (PCB/'Desktop-AI-Robot-F2R').rglob('*'):
        if path.suffix in ('.esch2','.epcb2','.ecfg','.epan2') and not path.name.startswith(('P02 Base','P3 ')):
            assert sha(path)==sha(PROJECT/path.relative_to(PCB/'Desktop-AI-Robot-F2R'))
    drc=pf.read(QA/'P02E-DRC.json')
    assert drc['state']=='passed' and not drc['totalCount'] and not drc['failedItems'] and not drc['violations']
    assert len(drc['groups'])>=8 and all(not x['count'] for x in drc['groups'])
    erc=pf.read(QA/'P02E-ERC.json')
    assert erc['passErrors']
    for group in erc['all']:
        assert group['type']=='warn' and group['rule']=='ATTRMATCHCODE'
        assert {p['name'].split('(')[0] for p in group['primitives']}<=set('J1 SW1 Q3 Q4 Q5 J4 U3 C21'.split())
    net=pf.netlist(QA/'P02E-sch.enet')
    assert len(net)==81 and net==pf.netlist(QA/'P02E-pcb.enet')
    base=pf.netlist(PCB/'核查/P02-sch.enet')
    assert set(net)==set(base)|NEW
    assert {r for r in base if base[r]!=net[r]}=={'R31','R32','U3'}
    for r,s in NETS.items():
        assert net[r][0]=={str(i):n for i,n in enumerate(s.split(),1)}
    assert net['U3'][1:] == ('TPS61022RWUR','C915088')
    assert [net[r][1] for r in ('R31','R86','R32','C58')]==['R0603-47k-0.1pct','R0603-27k-0.1pct','R0603-10k-0.1pct','GRM1885C1H102JA01D']
    head=pf.netlist(PCB/'核查/P01-sch.enet')
    assert not set(head)&net.keys()
    assert net['JB'][0]=={k:('3V3' if v=='3V3_H' else v) for k,v in head['JH'][0].items()}
    pads=pf.rows(QA/'P02E-焊盘.csv')
    bypad={x[0]:x[1:] for x in pads}
    assert len(bypad)==len(pads)==243
    assert {k:v[0] for k,v in bypad.items()}=={r+'.'+k:n for r,(pins,*_) in net.items()for k,n in pins.items()}
    for ref,*v in pf.rows(PCB/'核查/P02-焊盘.csv'):
        if ref.split('.')[0] not in MOVED:assert bypad[ref]==v,ref
    seen=set()
    for l in (QA/'P02E-IPC.ipc').read_text(encoding='utf8').splitlines():
        if l[:3] not in ('317','327') or l[20:26].strip()=='VIA':continue
        pin=l[27:31].strip()
        k=l[20:26].strip()+'.'+{'T1':'A1B12','T2':'B1A12'}.get(pin,pin)
        n,side,x,y,*_=bypad[k]
        assert k not in seen and (n or 'N/C')==l[3:17].strip(),k
        assert abs(float(x)-int(l[42:49])*.001)<.002 and abs(float(y)-int(l[50:57])*.001)<.002,k
        seen.add(k)
    assert seen==set(bypad)
    cpl=keyed(FAB/'P02E-CPL.csv')
    assert set(cpl)==set(net)
    for r,a in keyed(PCB/'生产/P02/F2-P02-CPL.csv').items():
        if r not in MOVED:
            for k in ('Mid X','Mid Y','Ref X','Ref Y','Pad X','Pad Y','Layer','Rotation','Footprint'):
                assert a[k]==cpl[r][k],(r,k)
    fitted=set()
    for row in table(FAB/'P02E-BOM.csv'):
        members=row['Designator'].split(',')
        assert len(members)==int(row['Quantity'])
        for r in members:
            assert r not in fitted and net[r][1:]==(row['Manufacturer Part'],row['Supplier Part']),r
            fitted.add(r)
    assert fitted==set(net)-NOBOM
    assembly=pf.rows(ROOT/'procurement/装配逐位-P02E.csv')
    assert {r[1]for r in assembly}==fitted and len(assembly)==78
    for r in assembly:
        assert r[2:4]==list(net[r[1]][1:]) and r[4]==cpl[r[1]]['Footprint']
    print('Native checks, source, all 243 pins, IPC, placement, BOM and P01 interface OK')
    file=FAB/'P02E-Gerber.zip'
    orig=PCB/'生产/P02/F2-P02-Gerber.zip'
    assert sha(file)==cam['sha256'] and sha(orig)==pf.HASHES['P02']
    with ZipFile(file) as z, ZipFile(orig) as old:
        assert z.testzip() is None
        geometry(z,old,pads)
        if resistance:
            import f2r_copper as fc
            before=fc.PATHS['P02']
            fc.PATHS['P02']=[('U3.3' if a=='U3.5' else a,b)for a,b in before]
        try:pf.check_layers(z,'P02',pads,cam,resistance)
        finally:
            if resistance:fc.PATHS['P02']=before
    print('PASS',cam['sha256'])

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--resistance',action='store_true')
    verify(parser.parse_args().resistance)
