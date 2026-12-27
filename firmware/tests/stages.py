"""Synthetic unit tests only. No measured build or flash."""
from pathlib import Path
import sys, tempfile, unittest, json

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from profiles import profile, verify
from r2_power import replay, FIELDS


class Stages(unittest.TestCase):
    def setUp(self):
        temp=tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.base=Path(temp.name)
        self.trace=self.base/'sim.csv'
        self.header=','.join(FIELDS)+'\n'
        self.sample='0,3.8,3.12,5.01,2.2,0,0\n'
        self.trace.write_text(self.header+self.sample+'10,3.8,3.15,4.82,2.54,0,0\n')
        self.empty=json.loads((ROOT/'measurements.example.json').read_text())
        self.good={k:True if v is False else v for k,v in self.empty.items()}
        self.good.update(record='SYNTHETIC',backlight_percent=10,path_mohm=123,peak_ma=2540,
                         harness_limit_ma=2600,stable_run_mv=3800,settle_ms=50,pan_center=1500,
                         tilt_center=1500,pan_sign=-1,tilt_sign=1)
        for case in ('start','reverse','brake','combined'):
            self.good['trace_'+case]='sim.csv'

    def test_stages(self):
        for i,s in enumerate(('first','screen','camera','daily')):
            cfg=profile(s,self.good,self.base)
            self.assertEqual(cfg['ROBOT_CAM_COMPATIBLE'],i>=2)
            self.assertEqual(cfg['ROBOT_PATH_MOHM']!=0,i>=3)
            self.assertEqual(cfg['ROBOT_BACKLIGHT_PERCENT']!=0,i>=1)
            if i:
                with self.assertRaises(ValueError): profile(s,self.empty)
        for k in self.good:
            if k=='board':continue
            with self.subTest(k=k),self.assertRaises(ValueError):
                profile('daily',{**self.good,k:self.empty[k]},self.base)
        for k,v in [('peak_ma',2701),('stable_run_mv',3799),('backlight_percent',True),
                    ('pan_sign',0),('tilt_center',1601),('harness_limit_ma',2500)]:
            with self.subTest(k=k),self.assertRaises(ValueError):
                profile('daily',{**self.good,k:v},self.base)

    def test_optics_and_audio(self):
        options=dict(cam_ev=-2,cam_mirror=True,cam_flip=True,level_mic=True)
        unlock=profile('camera',{**self.good,**options},self.base)
        for stage in ('first','screen'):
            safe=profile(stage,{**self.good,**options},self.base)
            for k,v in options.items():
                self.assertEqual(safe['ROBOT_'+k.upper()],0)
                self.assertEqual(unlock['ROBOT_'+k.upper()],v)
        self.assertFalse(unlock['ROBOT_PATH_MOHM'])
        self.assertFalse(unlock['ROBOT_SETTLE_MS'])
        for k,v in [('cam_ev',3),('cam_ev',True),('cam_flip',1),('level_mic','1'),('cam_mirror',None)]:
            with self.subTest(field=k),self.assertRaises(ValueError):
                profile('camera',{**self.good,k:v},self.base)

    def test_config(self):
        (self.base/'config').mkdir()
        out=self.base/'config/sdkconfig.json'
        good=profile('first',{})
        out.write_text(json.dumps({**good,'BOOTLOADER_APP_ROLLBACK_ENABLE':True}))
        verify(self.base,good)
        for k in good:
            out.write_text(json.dumps({**good,k:None,'BOOTLOADER_APP_ROLLBACK_ENABLE':True}))
            with self.assertRaises(ValueError):verify(self.base,good)

    def test_traces(self):
        for col,v,key in [(1,3.4,'RUN'),(2,2.99,'3V3_H'),(3,4.75,'J5'),(3,5.51,'J5'),
                          (4,2.61,'J4'),(5,1,'RESET'),(6,1,'TRIP')]:
            row='10,3.8,3.12,5,2.1,0,0'.split(',')
            row[col]=str(v)
            self.trace.write_text(self.header+self.sample+','.join(row))
            self.assertIn(key,replay(self.trace,2.6,10)['first_us_and_count'])
            with self.assertRaises(ValueError):profile('daily',self.good,self.base)
        for t in ['0','11','nan','inf','-1']:
            self.trace.write_text(self.header+self.sample+t+',3.8,3.12,5,2.1,0,0')
            with self.assertRaises(ValueError):replay(self.trace,2.6,10)


if __name__=='__main__':
    unittest.main()
