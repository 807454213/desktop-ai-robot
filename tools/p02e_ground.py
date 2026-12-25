"""Compare the ground return paths of P02 and P02E using the same DC model."""
import shapely as sh
import f2r_copper as fc
from verify_p02e import PCB, QA, FAB, ZipFile, pf


def ground(tag, pads, islands, find, island, holes):
    contacts = {k: (n, int(s) == 2, *map(float, (x, y, a, b))) for k,n,s,x,y,a,b in pads}
    source = 'U3.1' if 'U3.7' in contacts else 'U3.2'
    for r,t in [('R28.2','JB.2 JB.5'), ('U2.2','JB.2 JB.5'), (source,'J5.1 J6.1'), ('J4.1','C19.2 C20.2')]:
        group = [contacts[i] for i in (r+' '+t).split()]
        assert all(a[0]=='GND' for a in group)
        target = island(0,*group[0][2:4])
        copper = [sh.union_all([p for i,p in enumerate(layer) if find((s,i))==target])
                  for s,layer in enumerate(islands)]
        vias = [(x,y) for x,y,_ in holes['Drill_PTH_Through.DRL'] if island(0,x,y)==target]
        print(r,t,'mOhm (100/80 um)',*[round(float(fc.solve(copper,vias,group,1,k,None)[0]),3)
                                        for k in [.10,.08]],flush=True)


if __name__=='__main__':
    orig = fc.run
    try:
        fc.run = ground
        for name, path, folder in [('P02',PCB/'生产/P02/F2-P02-Gerber.zip',PCB/'核查'),
                                   ('P02E',FAB/'P02E-Gerber.zip',QA)]:
            print(name,flush=True)
            with ZipFile(path) as z:
                pf.check_layers(z,'P02',pf.rows(folder/(name+'-焊盘.csv')),pf.read(folder/(name+'-CAM.json')),True)
    finally:
        fc.run = orig
