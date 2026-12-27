"""Read-only R2 power sensitivity check and measured CSV replay. Never releases motion."""
import argparse
import csv
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OLD = ROOT / 'pcb/核查/R2/ngspice/仿真.csv'
FIELDS = ['time_us','run_v','head_v','j5_v','j4_a','reset','trip']


def estimate(load, initial, gap_us, cell=3.8, resistance=115, cap=400, esr=40):
    # Independent input and servo response sensitivities per R2 averaged netlist.
    run=cell
    for _ in range(60):
        def branch(power, r):
            radicand=run*run-4*r*power
            if radicand<=0:
                raise ValueError('source collapse')
            return 2*power/(run+math.sqrt(radicand))
        amps=branch(3.192*.6/.85,.00819)+branch(5.04*load/.8,.01022)
        new=cell-amps*resistance/1000
        if abs(new-run)<1e-10:
            break
        run=new
    else:
        raise ValueError('no stable DC solution')
    v5=initial-load*.008517-(load-.5)*(esr/1000+gap_us/cap)
    return v5,run,amps


def reason(run, head, j5, amps, limit=2.7):
    reject=[]
    if not 3.40<run<=4.70: reject.append('RUN')
    if not 3<=head<=3.30: reject.append('3V3_H')
    if not 4.8<=j5<=5.5: reject.append('J5')
    if not 0<=amps<=limit: reject.append('J4')
    return reject


def replay(path, limit, max_gap):
    if not 0<limit<=2.7 or not 0<max_gap<=100:
        raise ValueError('check J4 limit and sample interval')
    previous=None
    largest=0
    count=0
    faults={}
    minimum=[math.inf]*4
    maximum=[-math.inf]*4
    with path.open(encoding='utf-8-sig',newline='') as f:
        reader=csv.DictReader(f)
        if reader.fieldnames!=FIELDS: raise ValueError('CSV expected '+','.join(FIELDS))
        for row in reader:
            if None in row: raise ValueError('extra channels')
            t,r,h,v,a,rst,trip=values=[float(row[k]) for k in FIELDS]
            if not all(map(math.isfinite,values)) or rst not in (0,1) or trip not in (0,1) or t<0:
                raise ValueError('invalid row '+str(reader.line_num))
            if previous is not None:
                if t<=previous: raise ValueError('time must increase')
                largest=max(largest,t-previous)
            previous=t
            for i,x in enumerate((r,h,v,a)):
                minimum[i]=min(minimum[i],x)
                maximum[i]=max(maximum[i],x)
            for k in reason(r,h,v,a,limit)+(['RESET'] if rst else [])+(['TRIP'] if trip else []):
                if k not in faults: faults[k]=[t,0]
                faults[k][1]+=1
            count+=1
    if count<2 or largest>max_gap: raise ValueError('insufficient samples / gap too large')
    return dict(samples=count,max_gap_us=largest,minimum=minimum,maximum=maximum,first_us_and_count=faults)


def sweep(output=None):
    with OLD.open(encoding='utf-8-sig') as f:
        rows=list(csv.reader(f))[1:]
    assert len(rows)==4
    for name,*row in rows:
        load,v,gap,j5,head,run,amps=map(float,row)
        actual=estimate(load,v,gap)
        assert max(abs(x-y) for x,y in zip(actual,(j5,run,amps)))<.0002, (name,actual)
        print(name,'J5 margin mV',round((actual[0]-4.8)*1000,2),reason(run,head,j5,amps))
    results=[]
    for cell in (3.6,3.8,4.0,4.2):
        for resistance in (90,115,158,200):
            for v in (4.904,5.04):
                for gap in (25,50,75,100,150):
                    for ma in range(600,1501,50):
                        try:
                            j5,run,peak=estimate(ma/1000,v,gap,cell,resistance)
                            status='/'.join(reason(run,3.012744,j5,peak)) or 'within_model'
                        except ValueError:
                            j5=run=peak=0
                            status='collapse'
                        results.append([cell,resistance,v,gap,ma,round(j5,5),round(run,5),round(peak,5),status])
    if output:
        with output.open('w',newline='',encoding='utf-8-sig') as f:
            wr=csv.writer(f)
            wr.writerow(['cell_V','path_mOhm','initial_V','delay_us','load_mA','J5_V','RUN_V','J4_A','result'])
            wr.writerows(results)
    print(len(results),'corners, outside model limits',sum(r[-1]!='within_model' for r in results))
    for gap in (25,50,75,100,150):
        loads=[r[4] for r in results if r[:4]==[3.8,115,4.904,gap] and r[-1]=='within_model']
        print('low corner',gap,'us / highest sampled total mA inside model',max(loads,default=0))


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--out',type=Path)
    ap.add_argument('--trace',type=Path)
    ap.add_argument('--limit',type=float,default=2.7)
    ap.add_argument('--max-gap',type=float,default=10)
    args=ap.parse_args()
    if args.trace:
        report=replay(args.trace,args.limit,args.max_gap)
        print(report)
        raise SystemExit(int(bool(report['first_us_and_count'])))
    sweep(args.out)
