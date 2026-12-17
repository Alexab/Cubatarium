"""Frozen Release build and three finite M05 coalescing/dependency routes."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-coalescing-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);b=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))


def main():
    assert not (B/'registration.json').exists()
    current=source_snapshot(R)
    assert read(B/'baseline.json')['status']=='PASS_SOURCE_BOUND_LEGACY_KEY_COLLISION_COUNTEREXAMPLES_NO_RUNTIME_CLAIM'
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    command=['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    write(B/'registration.json',dict(source=current,head=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip(),contract=ref(R/'docs/streaming/S4_02_N14_M05_BOUNDARY_CONTRACT_2026_12_11.json'),baseline=ref(B/'baseline.json'),driver=ref(__file__),build=command))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    def process(args,p):
        p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(args,cwd=R,env=env,stdout=stdout,stderr=stderr)
            write(p/'running.json',dict(pid=child.pid,command=args))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=args,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
        write(p/'outcome.json',out);return out
    print('BUILD Release world_owned_storage_test',flush=True)
    build=process(command,B/'build');assert build['exit_code']==0 and not build['timeout'] and source_snapshot(R)==current
    exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe)
    rows=[]
    for label,selector in [('coalescing','--boundary-repair-envelope'),('common','--column-record-birth-source'),('lifecycle','--column-record-source-lifecycle')]:
        p=B/label;outcome=process([str(exe),selector,str(p/'raw.json')],p);raw=read(p/'raw.json')
        assert outcome['exit_code']==0 and not outcome['timeout'] and raw['status'].startswith('PASS') and 'exception' not in raw and source_snapshot(R)==current
        rows.append(dict(case=label,outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json'),executable=ref(exe)))
        write(B/'checkpoint.json',dict(completed=len(rows),passed=len(rows),last=label));print('PASS '+label,flush=True)
    write(B/'summary.json',dict(status='PASS_M05_COALESCING_AND_DEPENDENCY3_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),build=ref(B/'build/outcome.json'),executable=ref(exe),rows=rows,C03_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False))


if __name__=='__main__':main()
