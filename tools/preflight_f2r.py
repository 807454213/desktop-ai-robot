"""Read-only F2R preflight. Python 3.11+, gerbonara 1.6.3 and shapely 2.1.2.
Checks delivered layer geometry, not manufacturing tolerances or hardware function.
"""
import argparse
import csv
import hashlib
import json
import math
from collections import defaultdict
from pathlib import Path
import re
from zipfile import ZipFile

import gerbonara as gn
import gerbonara.graphic_primitives as gp
from shapely import Point, LineString, Polygon, union_all, get_parts, STRtree, box

ROOT = Path(__file__).resolve().parents[1]
PCB = ROOT / "pcb"
ARCHIVE = PCB / "核查"
HASHES = {
    "P01": "7c355bd5a3cfe08ce00ab4441e042b8c72313d29fb290f66af416093988bbe03",
    "P02": "f85cc9a7f7ead56e2bb0f9bf04c85033b6f82475b1c9ffd563683717c77d3437",
}


def read(p):
    return json.loads(p.read_text(encoding="utf-8-sig"))


def rows(p):
    with p.open(encoding="utf-8-sig", newline="") as f:
        return list(csv.reader(f))[1:]


def netlist(path):
    result = {}
    for c in read(path)["components"].values():
        ref = c["props"]["Designator"]
        assert ref not in result
        result[ref] = ({n: a.get("net", "") for n, a in c["pinInfoMap"].items() if n},
                       c["props"].get("Manufacturer Part"), c["props"].get("Supplier Part"))
    return result


def shape(p):
    assert p.polarity_dark, "This export should use positive primitives"
    if isinstance(p, gp.Circle):
        return Point(p.x, p.y).buffer(p.r, quad_segs=32)
    if isinstance(p, (gp.Arc, gp.Line)):
        points = [(p.x1, p.y1), (p.x2, p.y2)]
        if isinstance(p, gp.Arc):
            points = list(gp.approximate_arc(p.cx, p.cy, p.x1, p.y1, p.x2, p.y2,
                                             p.clockwise, max_error=0.0005))
        return LineString(points).buffer(p.width / 2, quad_segs=32)
    # Exported pours can have cutouts joined by coincident edges.
    return Polygon(p.to_arc_poly().approximate_arcs(0.0005).outline).buffer(0)


def check_layers(z, tag, pads, cam, resistance):
    layers = {}
    for name in z.namelist():
        ext = name[-3:]
        if ext in ("GTL", "GBL", "GTS", "GBS", "GTP", "GBP", "GKO"):
            g = gn.GerberFile.from_string(z.read(name).decode())
            assert len(g.objects) == cam["objects"][ext]
            layers[ext] = union_all([shape(p) for o in g.objects for p in o.to_primitives()])
    edge = layers["GKO"]
    x0, y0, x1, y1 = edge.bounds
    assert all(abs(a - b) < 0.002 for a, b in zip((x1-x0-0.1, y1-y0-0.1), cam["size"]))
    # Copper topology before drill removal, with plated holes linking the two planes.
    islands = [get_parts(layers[s]) for s in ("GTL", "GBL")]
    trees = [STRtree(a) for a in islands]
    parent = {}

    def find(key):
        parent.setdefault(key, key)
        if parent[key] != key:
            parent[key] = find(parent[key])
        return parent[key]

    def island(side, x, y):
        hits = trees[side].query(Point(x, y), predicate="intersects")
        assert len(hits) == 1, (tag, side, x, y, hits)
        return find((side, int(hits[0])))

    holes = {}
    for name in ("Drill_PTH_Through.DRL", "Drill_NPTH_Through.DRL", "Drill_PTH_Through_Via.DRL"):
        items = gn.ExcellonFile.from_string(z.read(name).decode()).objects
        assert len(items) == cam["objects"][name]
        holes[name] = []
        for o in items:
            (a, b), (c, d) = o.bounding_box(unit=gn.utils.MM)
            x, y = (a+c)/2, (b+d)/2
            holes[name].append((x, y, min(c-a, d-b)))
            if name == "Drill_PTH_Through.DRL":
                parent[island(0, x, y)] = island(1, x, y)
    for via in holes["Drill_PTH_Through_Via.DRL"]:
        assert via in holes["Drill_PTH_Through.DRL"]
    nets, labels = defaultdict(set), defaultdict(set)
    for ident, net, layer, x, y, w, h in pads:
        if not ident.split(".")[1]:
            continue
        x, y = float(x), float(y)
        side = int(layer) == 2
        idx = island(int(side), x, y)
        key = net or "NC:" + ident
        nets[key].add(idx)
        labels[idx].add(key)
        assert layers["GBS" if side else "GTS"].covers(Point(x, y)), ident
    splits = [n for n, v in nets.items() if len(v) != 1]
    shorts = [v for v in labels.values() if len(v) != 1]
    assert not splits and not shorts, (tag, splits, shorts)
    if resistance:
        import f2r_copper
        f2r_copper.run(tag, pads, islands, find, island, holes)
    print(tag, "CAM islands by net, including unique NC:", len(nets), "shorts/splits: 0/0")
    if tag == "P01":
        for y in (-11.35, -8.25):
            for i in range(4):
                x = -15.85 + 0.5*i
                assert layers["GTP"].covers(box(x-.1499, y-.4249, x+.1499, y+.4249))
                if i < 3:
                    gap = 2 * layers["GTS"].distance(Point(x+.25, y))
                    assert abs(gap-.0984) < .0001, gap
        print("U6: 8 paste pads, mask bridges 0.0984 mm")
    else:
        for name, x, y, w, h in (("U1", -5.80102, -2.25089, 2.8, 2.8), ("U7", -15.8, .1, 1, 1.6)):
            area = box(x-w/2, y-h/2, x+w/2, y+h/2)
            via = [(a, b, d) for a, b, d in holes["Drill_PTH_Through_Via.DRL"] if area.contains(Point(a, b))]
            assert len(via) == (6 if name == "U1" else 0)
            for a, b, d in via:
                assert abs(d-.3) < .0001 and layers["GTS"].covers(Point(a, b))
                assert layers["GBS"].distance(Point(a, b)) > d/2
            print(name, "thermal vias", len(via))


def board(tag, resistance):
    def audit(ext):
        return read(ARCHIVE / f"{tag}-{ext}.json")
    def prod(name):
        return PCB / "生产" / tag / f"F2-{tag}-{name}"
    design = netlist(ARCHIVE / f"{tag}-sch.enet")
    assert design == netlist(ARCHIVE / f"{tag}-pcb.enet")
    pads = rows(ARCHIVE / f"{tag}-焊盘.csv")
    actual = set()
    for ident, net, *_ in pads:
        ref, n = ident.split(".")
        if n:
            assert design[ref][0][n] == net, ident
            actual.add(ident)
    assert actual == {f"{r}.{n}" for r, (pins, *_) in design.items() for n in pins}
    cam, copper = audit("CAM"), audit("独立复核")
    pcbfile, = (PCB / "Desktop-AI-Robot-F2R/pcb").glob(f"{tag} *.epcb2")
    assert hashlib.sha256(pcbfile.read_bytes()).hexdigest() == copper["sha256"]
    assert not copper["shorts"] and not copper["net_groups_without_pour"]
    drc, erc = audit("DRC")["drc"], audit("ERC")
    assert drc["state"] == "passed" and not drc["totalCount"] and not drc["failedItems"]
    assert erc["passErrors"] and all(e["rule"] == "ATTRMATCHCODE" and e["type"] == "warn" for e in erc["all"])
    assembly = {r[1]: r for r in rows(ROOT / "procurement/装配逐位-F2R.csv") if r[0] == tag}
    issued = set()
    for r in rows(prod("BOM.csv")):
        refs = r[3].split(",")
        assert len(refs) == int(r[1])
        for ref in refs:
            assert ref not in issued and design[ref][1:] == (r[6], r[8])
            assert assembly[ref][2:5] == [r[6], r[8], r[4]], ref
            issued.add(ref)
    assert set(assembly) == issued == set(design)-set(cam["not_populated"])
    cpl = rows(prod("SMT-CPL.csv"))
    assert {r[0] for r in cpl} == issued-set(cam["manual"]) and len(cpl) == cam["smt"]
    assert hashlib.sha256(prod("Gerber.zip").read_bytes()).hexdigest() == HASHES[tag] == cam["sha256"]
    with ZipFile(prod("Gerber.zip")) as z:
        assert z.testzip() is None
        check_layers(z, tag, pads, cam, resistance)
    print(tag, len(actual), "pins,", len(issued), "fitted,", len(cpl), "CPL")
    return {ref: pins for ref, (pins, *_) in design.items()}


def signals(net):
    assert {i: ("3V3" if v == "3V3_H" else v) for i, v in net["JH"].items()} == net["JB"]
    # Freeze the board mapping, including the known voltage mismatch at pin 11.
    j2 = ["", "GND", "CAM_SDA", "CAM_AVDD", "CAM_SCL", "CAM_RST_N", "CAM_VSYNC",
          "CAM_PWDN", "CAM_HREF", "CAM_DVDD", "3V3_SENS", "CAM_D7", "CAM_XCLK_S",
          "CAM_D6", "GND", "CAM_D5", "CAM_PCLK_S", "CAM_D4", "CAM_D0", "CAM_D3",
          "CAM_D1", "CAM_D2", "", ""]
    assert net["J2"] == {str(i): v for i, v in enumerate(j2, 1)}
    assert net["R56"] == {"1": "3V3_SENS", "2": "CAM_RST_N"}
    assert [net["U6"][i] for i in ("2", "6", "8")] == ["CAM_XCLK", "XCLK_BUF", "3V3_SENS"]
    assert net["R59"] == {"1": "XCLK_BUF", "2": "CAM_XCLK_S"}
    assert net["R60"] == {"1": "CAM_PCLK_S", "2": "CAM_PCLK"}
    print("HOLD P01: J2.11 = 3V3_SENS, 75 mm module drawing specifies 2.8 V DOVDD.")
    for name, terminals in {
        "ILIM_SET": "U7.2 R8.1 R11.1", "BQ_ILIM": "U1.8 R10.1", "ADP_SEL": "J8.1 R11.2",
        "CHG_VBUS": "U7.1 C4.1 U1.1 U1.24", "CAM_DVDD": "U5.5 C33.1 J2.10",
        "CAM_AVDD": "U4.5 C31.1 J2.4", "CAM_SDA": "U12.4 R53.2 J2.3",
        "CAM_SCL": "U12.5 R54.2 J2.5", "BST_EN": "R35.2 U3.4",
    }.items():
        assert {f"{r}.{i}" for r in net for i, v in net[r].items() if v == name} == set(terminals.split()), name
    assert net["J2"]["11"] == net["R53"]["1"] == net["R54"]["1"] == "3V3_SENS"
    fw = (ROOT / "firmware/main/board/pins.hpp").read_text(encoding="utf8")
    gpio = {k: int(v) for k,v in re.findall(r"(\w+) = (\d+)", fw)}
    # Module D2..D9, listed by increasing bit significance.
    data_pins = [19, 21, 22, 20, 18, 16, 14, 12]
    assert [net["J2"][str(i)] for i in data_pins] == [f"CAM_D{i}" for i in range(8)]
    keys = "vrun en sda scl vsync href pclk audio amp xclk dm dp key mosi sclk dc bl pdm_clk pdm_data usb privacy pan tilt"
    names = "VRUN_ADC SERVO_EN CAM_SDA CAM_SCL CAM_VSYNC CAM_HREF CAM_PCLK AUD_PWM AMP_EN CAM_XCLK USB_DM USB_DP KEY_FUNC LCD_MOSI LCD_SCLK LCD_DC LCD_BL MIC_CLK MIC_DATA USB_VALID PRIV_SENSE PAN_PWM TILT_PWM"
    mapping = {s: gpio[k] for s,k in zip(names.split(), keys.split(), strict=True)}
    mapping.update({f"CAM_D{i}": int(v) for i,v in enumerate(re.search(r"data\{([^}]+)",fw)[1].split(","))})
    physical = [4,5,6,7,15,16,17,18,8,19,20,3,46,9,10,11,12,13,14,21,47,48,45,0,35,36,37,38,39,40,41,42,44,43,2,1]
    assert len(set(mapping.values())) == len(mapping) == 31
    for name, pin in mapping.items():
        assert net["U12"][str(physical.index(pin)+4)] == name, name
    print("31 GPIO and 10 JB/JH contacts match")

def budgets():
    # Sensitivity cases, NOT measurements. Currents here are totals per rail.
    for r in (66.5, 66.5*27/(66.5+27)):
        print("U7 mA:", *(round(i, 2) for i in
              (25230/(1.01*r)**1.016, 23950/r**.977, 22980/(.99*r)**.94)))
    print("U2 and U3 feedback endpoints in V")
    for sign in (-1, 1):
        ratio = (1+.001*sign)/(1-.001*sign)
        print("3V3", (.600+.012*sign)*(1+4.32*ratio)+sign*50e-9*43200*(1+.001*sign),
              "V5S", (1.2+.018*sign)*(1+3.16*ratio))
    print("TS trip points, nominal B3950, not hysteresis or cell approval")
    for ratio in (.724, .733, .742, .337, .342, .351):
        ntc = 1 / ((1/ratio-1)/8660 - 1/150000)
        temp = 1/(1/298.15+math.log(ntc/10000)/3950)-273.15
        print(round(ratio*100, 1), "%", round(ntc), "ohm", round(temp, 2), "C")
    print("3V3-only budget at CHG_VBUS=4.3 V, 85% per stage, no battery or charging")
    for limit in (.3512, .3967, .4487, 478/430):
        print(limit, "A input ->", round(4.3*limit*.85**2/3.192, 3), "A at 3V3")
    print("V5S A | RUN W | RUN A at 3.35 | U3 average/valley A | "
          "RUN at 3.80 V/115 mOhm | admission V per firmware at 65/115/180 mOhm")
    v = 3.35
    for amps in (.5, .766, 1, 1.2, 1.5, 2):
        load = 3.192*.6/.85 + 5*amps/.8
        iavg = 5*amps/(v*.8)
        ripple = v*(1-v/5)/(1e6*1e-6)
        # High-voltage root for a constant-power load. No regulator loop model.
        run = (3.8 + math.sqrt(3.8**2-4*.115*load))/2
        peak_ma = max(2540, math.ceil(1000*load/v))
        gate = [math.ceil((3470000+peak_ma*r)/50000)*.05 for r in (65,115,180)]
        print(" ".join(f"{x:.3f}" for x in (amps, load, load/v, iavg, iavg-ripple/2, run, *gate)))
    for c in (514, 400):
        print("V5S", c, "uF: 1A deficit for 100us, 40mOhm ESR, drop V",
              round(100/c+.040, 3), "ideal charge to 5V at 1A ms", round(5*c/1000, 3))
    print("VRUN filter: 0.4V rectangular dip, peak error referred to RUN")
    for ms in (.1, 1, 5):
        print(ms, "ms ->", round(400*(1-math.exp(-ms/5)), 2), "mV indicated drop")
    print("3V3 budget at 3.121V low corner, 60mOhm sensed Cu + 80mOhm other")
    for amps in (.6, .8):
        head = 3.121 - amps*(.060+.080)
        print(amps, "A ->", round(head, 3), "V, with 0.4A gap, 1us and 20uF:", round(head-.020, 3))
    print("V5S at 1.5A: valley current sensitivity, illustrative efficiencies and L3 tolerance")
    for efficiency in (.75, .8, .9):
        print(efficiency, [round(7.5/(v*efficiency)-v*(1-v/5)/(2*L), 3) for L in (.8, 1., 1.2)])


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O: preflight needs assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--resistance", action="store_true", help="Positive rail meshes. Needs numpy and scipy.")
    args = parser.parse_args()
    signals(board("P01", args.resistance) | board("P02", args.resistance))
    budgets()
