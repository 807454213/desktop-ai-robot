"""First-pass clearance from measured parts. All dimensions in mm. Never clears hardware."""
import argparse
import json
import math
from pathlib import Path

example = Path(__file__).resolve().parents[1]/'9P-fit/dimensions.example.json'
nominal = json.loads(example.read_text(encoding='utf-8'))


def inspect(d):
    if not isinstance(d, dict) or d.keys() != nominal.keys():
        raise ValueError('expected exactly the fields in dimensions.example.json')
    for key, default in nominal.items():
        series = d[key] if isinstance(default, list) else [d[key]]
        length = len(default) if isinstance(default, list) else 1
        if not isinstance(series, list) or len(series) != length:
            raise ValueError(key)
        signed = key in ('active_offset_XZ', 'print_shrink_percent_XZ')
        if not all(type(x) in (float,int) and -100 < x < 500 and (signed or x > 0) for x in series):
            raise ValueError(key)
    x,z = [1-v/100 for v in d['print_shrink_percent_XZ']]
    if not all(0.9 <= s <= 1.1 for s in [x,z]):
        raise ValueError('scale outside model')
    width,height,depth = d['screen_WHD']
    px,pz = d['hole_pitch_XZ']
    w,h = d['active_WH']
    dx,dz = d['active_offset_XZ']
    # X toward viewer's right, Z up. Trim centre Z 107.5, LCD centre Z 107.2.
    # Window follows the nominal trim geometry, film cut after physical registration.
    gap = {
        'pocket_X_side': (82.18*x-width)/2,
        'pocket_Z_side': (55.8*z-height)/2,
        'pin_radial': (d['hole_min']-d['printed_pin_max']-math.hypot(px-76.56*x,pz-40*z))/2,
        'window_X': (59-w)/2-abs(3.8*x+dx),
        'window_Z': (44.6-h)/2-abs(-.3*z+dz),
        'screen_camera_Z': (139.55-107.2)*z-(height+d['camera_XYZ'][2])/2
    }
    alerts = [k for k,v in gap.items() if v <= 1e-8]
    if abs(depth-4.4)>1e-8:
        alerts.append('review clamp depth and pad compression')
    for k in ('P01_XYZ','P02_XYZ','camera_XYZ','pack_XYZ'):
        if any(a>b for a,b in zip(d[k],nominal[k])):
            alerts.append('outside nominal envelope: '+k)
    return {'nominal_gap_mm':{k:round(v,4) for k,v in gap.items()},'review':alerts,
            'pending':'hole offsets, bosses, FPC, lens, cutouts, connectors, clips, solder, wiring, physical trial'}


if __name__=='__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('record',type=Path,nargs='?',default=example)
    p.add_argument('--test',action='store_true')
    a = p.parse_args()
    if a.test:
        assert not inspect(nominal)['review']
        for key,val,flag in [('print_shrink_percent_XZ',[.7,.7],'pin_radial'),
                            ('active_offset_XZ',[-4.6,0],'window_X'),
                            ('camera_XYZ',[9,11.4,10],'screen_camera_Z'),
                            ('P02_XYZ',[76,50,1.6],'outside nominal envelope: P02_XYZ')]:
            assert flag in inspect({**nominal,key:val})['review']
        try:
            inspect({**nominal,'hole_min':float('nan')})
        except ValueError:
            pass
        else:
            raise AssertionError('bad measurement accepted')
    out=inspect(json.loads(a.record.read_text(encoding='utf-8-sig')))
    print(json.dumps(out,ensure_ascii=False,indent=2))
    if out['review']:
        raise SystemExit(1)
