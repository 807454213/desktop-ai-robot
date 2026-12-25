"""Read-only R2 production check. Run with normal Python assertions enabled."""
from pathlib import Path
from zipfile import ZipFile
from collections import Counter
import math
import preflight_f2r as pf
from verify_p02e import sha, geometry, gerber, drill
import f2r_copper as fc
import sys
from shapely import Point, box, union_all

root = Path(__file__).resolve().parents[1]
pcb = root/'pcb'
qa = pcb/'核查/R2'
fab = pcb/'生产/R2'
project = pcb/'Desktop-AI-Robot-F2R-R2'
def check(i, dc):
    tag = f'P0{i}R2'
    prefix = 'P01' if i==1 else 'P02E/P02E'
    def prior(name):
        return pcb/'核查'/(prefix+'-'+name)
    def report(name):
        return qa/(tag+'-'+name)
    board = next(project.glob('pcb/P0%d *.epcb2'%i))
    cam = pf.read(report('CAM.json'))
    assert cam['pcb_sha256']==sha(board)
    drc = pf.read(report('DRC.json'))
    assert drc['state']=='passed' and not drc['totalCount'] and not drc['failedItems'] and not drc['violations']
    assert len(drc['groups'])>=8 and all(not g['count'] for g in drc['groups'])
    schematic = pf.netlist(prior('sch.enet'))
    assert schematic==pf.netlist(report('pcb.enet'))
    pads = pf.rows(prior('焊盘.csv'))
    remaining = list(pads)
    for s in report('IPC.ipc').read_text(encoding='utf8').splitlines():
        if s[:3] not in ('327','317') or s[20:26].strip()=='VIA':
            continue
        ref = s[20:26].strip()
        no = s[27:31].strip()
        if ref=='J1':
            no = {'T1':'A1B12','T2':'B1A12'}.get(no,no)
        unit = .00254 if i==1 else .001
        x,y = int(s[42:49])*unit,int(s[50:57])*unit
        hits = [p for p in remaining if p[0]==ref+'.'+no and (p[1] or 'N/C')==s[3:17].strip()
                and abs(x-float(p[3]))<.002 and abs(y-float(p[4]))<.002]
        assert len(hits)==1,(s,hits)
        remaining.remove(hits[0])
    assert not remaining,remaining
    assert {p[0] for p in pads if not p[0].endswith('.')}=={key+'.'+pin for key,(pins,*_) in schematic.items() for pin in pins}
    target = fab/(tag+'-Gerber.zip')
    orig = pcb/'生产'/('P01/F2-P01-Gerber.zip' if i==1 else 'P02E/P02E-Gerber.zip')
    assert sha(target)==cam['sha256']
    with ZipFile(target) as z, ZipFile(orig) as prev:
        assert z.testzip() is None
        if i==2:
            geometry(z,prev,pads)
        else:
            for name in ('NPTH_Through','PTH_Through'):
                def fixed(file):
                    items = drill(file,name)
                    if name=='PTH_Through':
                        items.subtract(drill(file,'PTH_Through_Via'))
                    return +items
                assert fixed(z)==fixed(prev)
            for a,c,b,d in drill(z,'PTH_Through_Via'):
                for ref,_,side,x,y,width,height in pads:
                    if side=='3':
                        continue
                    x,y,width,height=map(float,(x,y,width,height))
                    assert box(x-width/2,y-height/2,x+width/2,y+height/2).distance(Point((a+b)/2,(c+d)/2))>=(b-a)/2+.05,ref
        for layer in ('GKO','GTS','GBS','GTO','GBO','GTP','GBP'):
            def surface(file):
                return union_all([pf.shape(p) for o in gerber(file,layer).objects for p in o.to_primitives()])
            delta=surface(z).symmetric_difference(surface(prev)).area
            print(tag,layer,'area difference mm2',round(delta,6))
            assert delta<.01,(layer,delta)
        pf.check_layers(z,'P0%d'%i,pads,cam,dc)
    print('PASS',tag,len(pads),'pad coordinates, IPC, netlist, native DRC, CAM',sha(target))

if __name__=='__main__':
    if not __debug__:
        raise RuntimeError('Run without -O')
    fc.PATHS['P02']=[('U3.3' if a=='U3.5' else a,b) for a,b in fc.PATHS['P02']]
    for i in (1,2):
        check(i,'--resistance' in sys.argv)
