"""F2R positive-rail DC sheet-resistance estimates. Requires numpy, scipy, preflight_f2r."""
import numpy as np
from scipy.sparse import coo_matrix
from scipy.sparse.linalg import spsolve
from scipy.sparse.csgraph import connected_components
import shapely as sh

# 35 um Cu at 20 C; illustrative barrel resistance for a 0.3 mm via.
SHEET_MOHM = 1.724e-8 / 35e-6 * 1e3
VIA_MOHM = 1.5
PATHS = {
    "P02": [
        ("J4.3", "U1.13 U1.14"), ("U1.15 U1.16", "Q3.2 Q4.2"),
        ("Q3.3 Q4.3", "L3.1"), ("Q3.3 Q4.3", "U2.4"),
        ("U3.5", "J5.2"), ("U3.5", "J6.2"), ("L2.2", "JB.1"),
        ("J1.A4B9 J1.B4A9", "Q5.2"), ("Q5.3", "U7.6"), ("U7.1", "U1.24")
    ],
    "P01": [("JH.1", "U12.2"), ("JH.1", "SW2.1"), ("SW2.2", "J2.11")]
}


def run(tag, pads, islands, find, island, holes):
    contacts = {k: (n, int(s) == 2, *map(float, (x,y,w,h))) for k,n,s,x,y,w,h in pads}
    for source, sink in PATHS[tag]:
        group = [contacts[s] for s in (source+" "+sink).split()]
        net, side, x, y, _, _ = group[0]
        assert all(c[0] == net for c in group)
        target = island(int(side), x, y)
        copper = [sh.union_all([p for i,p in enumerate(layer) if find((s,i)) == target])
                  for s,layer in enumerate(islands)]
        vias = [(x,y) for x,y,_ in holes["Drill_PTH_Through.DRL"] if island(0,x,y) == target]
        sense = {"3V3":"R27.1", "V5S":"R31.1", "RUN":"R29.1"}.get(net)
        tap = contacts.get(sense)
        results = [solve(copper, vias, group, len(source.split()), step, tap) for step in (.08,.04)]
        print(tag, net, source, "->", sink, "mOhm (80/40 um)", *(round(r,2) for r, _ in results))
        if tap:
            print("   drop from", sense, "to sink, mV/A", *(round(s,2) for _,s in results))


def solve(copper, vias, group, boundary, step, tap):
    # Four-neighbor grid. Solid lands before drilling. Short each terminal group together.
    x0,y0,x1,y1 = sh.total_bounds(copper)
    x, y = np.meshgrid(np.arange(x0-step/2,x1+step,step), np.arange(y0-step/2,y1+step,step))
    inside = np.stack([sh.contains_xy(c,x,y) for c in copper])
    ids = np.full(inside.shape,-1,dtype=int)
    ids[inside] = np.arange(inside.sum())+2
    for i, (_,s,a,b,w,h) in enumerate(group):
        mask = (abs(x-a)<w*.44) & (abs(y-b)<h*.44) & inside[int(s)]
        assert mask.any()
        ids[int(s), mask] = int(i>=boundary)
    # Renumber all nodes after contact merging.
    keep = ids>=0
    ids[keep] = np.unique(ids[keep],return_inverse=True)[1]
    edges = []
    for axis in (1,2):
        j = np.roll(ids,1,axis)
        use = (ids>=0) & (j>=0) & (j!=ids)
        edges.append((ids[use],j[use],np.full(use.sum(),1/SHEET_MOHM)))
    for a,b in vias:
        i,j = round((b-y[0,0])/step),round((a-x[0,0])/step)
        assert min(ids[:,i,j])>=0
        edges.append(([ids[0,i,j]],[ids[1,i,j]],[1/VIA_MOHM]))
    u,v,w = (np.concatenate(q) for q in zip(*edges))
    g = coo_matrix((np.r_[w,w,-w,-w],(np.r_[u,v,u,v],np.r_[u,v,v,u]))).tocsr()
    _,component = connected_components(g)
    assert component[0] == component[1]
    g = g[component==component[0]][:,component==component[0]]
    # Node 0 grounded. Inject 1 A at node 1.
    b = np.zeros(g.shape[0]-1)
    b[0] = 1
    potential = np.r_[0., spsolve(g[1:,1:], b)]
    sense = None
    if tap:
        _, s, a, b, w, h = tap
        nodes = ids[int(s), (abs(x-a)<w*.35) & (abs(y-b)<h*.35) & inside[int(s)]]
        assert nodes.size and np.all(component[nodes] == component[0])
        sense = potential[1] - np.mean(potential[np.cumsum(component == component[0])[nodes]-1])
    return potential[1], sense
