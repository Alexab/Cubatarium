"""One frozen Release build and the exact original M04 B07 fourteen routes."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
D=R/'docs/streaming';B=R/'build/desktop-msvc/s4-blockmerge-source/m04-b07-final14-r1'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,x):Path(p).write_text(json.dumps(x,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);x=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))


def main():
    parent=read(D/'S4_02_A05_N14_II_M04_RECORD_BIRTH_CONTRACT_2026_12_04.json')
    commands=parent['commands'];assert len(commands['routes'])==14
    build=commands['build'].split();assert build[:6]==['cmake','--build','build/desktop-msvc','--config','Release','--target']
    targets=build[6:build.index('--parallel')];assert len(targets)==8
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    snapshot=source_snapshot(R);B.mkdir(exist_ok=False)
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    registration=dict(source=snapshot,head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip(),contract=ref(D/'S4_02_M04_B07_FINAL14_CONTRACT_2026_12_11.json'),parent=ref(D/'S4_02_A05_N14_II_M04_RECORD_BIRTH_CONTRACT_2026_12_04.json'),driver=ref(__file__),routes=commands['routes'],build=build)
    write(B/'registration.json',registration)
    def process(command,p):
        p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        value=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
        write(p/'outcome.json',value);return value
    result=process(build,B/'build');assert result['exit_code']==0 and not result['timeout'] and source_snapshot(R)==snapshot
    archives={}
    for target in targets:
        path=B/(target+'.exe');shutil.copy2(R/'build/desktop-msvc/Release'/(target+'.exe'),path);archives[target]=ref(path)
    markers={6:'column_flow_scheduler_test: OK',7:'column_emerge_bump_test: OK',8:'column_desired_stage_test: OK',9:'column_job_graph_stage_test: PASS',10:'chunk_render_demand_test OK',11:'pending_light_coverage_test: OK',12:'demanded_air_lifetime_test: OK',13:'light_calculation_certificate_test: OK'}
    rows=[]
    for index,original in enumerate(commands['routes']):
        assert source_snapshot(R)==snapshot
        p=B/f'route{index+1:02}';parts=original.split();target=parts[0][:-4];assert target in archives
        args=[str(p/'raw.json') if x.startswith('<') else x for x in parts[1:]]
        command=[archives[target]['path'],*args]
        outcome=process(command,p);passed=outcome['exit_code']==0 and not outcome['timeout']
        raw=p/'raw.json'
        if index<6:
            data=read(raw) if raw.exists() else {}
            passed=passed and data.get('status','').startswith('PASS') and 'exception' not in data
        else:passed=passed and (p/'stdout.log').read_text(encoding='utf-8').rstrip().endswith(markers[index])
        passed=passed and source_snapshot(R)==snapshot
        row=dict(index=index+1,original_route=original,status='PASS' if passed else 'FAIL',outcome=ref(p/'outcome.json'),executable=archives[target],raw=ref(raw) if raw.exists() else None)
        rows.append(row);write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['status']=='PASS' for x in rows),last=row))
        print(row['status']+' '+str(index+1)+'/14 '+original,flush=True)
        if not passed:break
    okay=len(rows)==14 and all(x['status']=='PASS' for x in rows)
    write(B/'summary.json',dict(status='PASS_ORIGINAL14_RELEASE_ROUTES_NATIVE_SOURCE_JOIN_OPEN' if okay else 'FAIL_OR_INCOMPLETE_ORIGINAL14',registration=ref(B/'registration.json'),build=ref(B/'build/outcome.json'),executables=archives,rows=rows,B07_complete=False,M04_complete=False,N14_complete=False,full_S0_S6_complete=False))
    raise SystemExit(0 if okay else 2)


if __name__=='__main__':main()
