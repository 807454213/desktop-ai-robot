"""Build a measured variant in its own directory. No port selection, flashing or credential access."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT.parent/'tools'))
from r2_power import replay

STAGES=('first','screen','camera','daily')


def require(ok, field):
    if not ok:
        raise ValueError('Missing or out-of-range evidence: '+field)


def profile(name, evidence, base=ROOT):
    stage=STAGES.index(name)
    def require_checks(*keys):
        for key in keys:
            require(evidence.get(key) is True,key)
    def number(key,lo,hi):
        x=evidence.get(key)
        require(type(x) is int and lo<=x<=hi,key)
        return x
    config=dict(BACKLIGHT_PERCENT=0,CAM_COMPATIBLE=False,PATH_MOHM=0,SETTLE_MS=0,
                START_MA=2540,PAN_CENTER=1500,TILT_CENTER=1500,PAN_SIGN=False,TILT_SIGN=False,CAM_MIRROR=False,CAM_FLIP=False,CAM_EV=0,LEVEL_MIC=False)
    if stage:
        require(evidence.get('board')=='P01R2+P02R2/9P','board')
        require(isinstance(evidence.get('record'),str) and evidence['record'].strip(),'record')
        require_checks('u7_both_ranges','j8_open','rails','display_pinout','backlight_logic_active_high')
        config['BACKLIGHT_PERCENT']=number('backlight_percent',1,100)
    if stage>=2:
        require_checks('grid_and_color','direct_pair','camera_fpc','camera_rails','sccb','privacy_switch')
        config['CAM_COMPATIBLE']=True
        for key in ('cam_mirror','cam_flip','level_mic'):
            value=evidence.get(key,False)
            require(type(value) is bool,key)
            config[key.upper()]=value
        if 'cam_ev' in evidence:
            config['CAM_EV']=number('cam_ev',-2,2)
    if stage>=3:
        require_checks('camera_privacy_test','thermal','braking','fault_cutoff','travel','harness','servo_fixture')
        path=number('path_mohm',1,1000)
        peak=number('peak_ma',2540,2700)
        limit=number('harness_limit_ma',peak,2700)
        threshold=((3470000+peak*path+49999)//50000)*50
        number('stable_run_mv',threshold,4700)
        config.update(PATH_MOHM=path,START_MA=peak,SETTLE_MS=number('settle_ms',1,1000))
        for axis in ['pan','tilt']:
            sign=number(axis+'_sign',-1,1)
            require(sign!=0,axis+'_sign')
            config[axis.upper()+'_SIGN']=sign<0
            config[axis.upper()+'_CENTER']=number(axis+'_center',1400,1600)
        for case in ['start','reverse','brake','combined']:
            trace=evidence.get('trace_'+case)
            require(isinstance(trace,str) and trace.strip(),'trace_'+case)
            report=replay(base/trace,limit/1000,10)
            require(not report['first_us_and_count'] and report['maximum'][3]*1000<=peak,'trace_'+case)
    return {'ROBOT_'+k:v for k,v in config.items()}


def verify(path, wanted):
    got=json.loads((path/'config/sdkconfig.json').read_text(encoding='utf-8'))
    for k,v in wanted.items():
        require(type(got.get(k)) is type(v) and got[k]==v,'sdkconfig '+k)
    require(got.get('BOOTLOADER_APP_ROLLBACK_ENABLE') is True,'rollback')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('stage',choices=STAGES)
    p.add_argument('--record',type=Path)
    p.add_argument('--verify',type=Path)
    p.add_argument('--idf',type=Path)
    args=p.parse_args()
    source=args.record
    cfg=profile(args.stage,json.loads(source.read_text(encoding='utf-8-sig')) if source else {},
                source.resolve().parent if source else ROOT)
    if args.verify:
        verify(args.verify,cfg)
    elif args.idf:
        def val(x):
            return ('y' if x else 'n') if type(x) is bool else str(x)
        text=''.join('CONFIG_'+k+'='+val(v)+'\n' for k,v in cfg.items())
        key=hashlib.sha256(text.encode()+(ROOT/'sdkconfig.defaults').read_bytes()).hexdigest()[:12]
        build=ROOT/f'build-stage-{args.stage}-{key}'
        build.mkdir(exist_ok=True)
        defaults=build/'profile.defaults'
        defaults.write_text(text,encoding='utf-8')
        def idf(cmd):
            subprocess.run([sys.executable,str(args.idf),'-B',str(build),'-D','SDKCONFIG='+str(build/'sdkconfig'),
                '-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults;'+str(defaults),cmd],cwd=ROOT,check=True)
        idf('reconfigure')
        verify(build,cfg)
        idf('build')
        verify(build,cfg)
        subprocess.run([sys.executable,str(ROOT/'tools/check_image.py'),str(build)],check=True)
        print(build)
    print('Validated stage:',args.stage, cfg)


if __name__=='__main__':
    try:
        main()
    except (ValueError,TypeError,OSError) as e:
        raise SystemExit(str(e))
