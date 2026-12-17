"""Frozen eight-target Release package for connected repair-distance policies."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-c03-owner-pricing-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);b=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))


def main():
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    contract_path=R/'docs/streaming/S4_02_M05_C03_OWNER_PRICING_CONTRACT_2026_12_11.json';contract=read(contract_path)
    targets=contract['targets'];assert targets==['world_owned_storage_test']
    current=source_snapshot(R);B.mkdir(exist_ok=False)
    write(B/'registration.json',dict(source=current,head=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip(),contract=ref(contract_path),driver=ref(__file__),targets=targets))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    def process(args,p,timeout_seconds):
        assert source_snapshot(R)==current;p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(args,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=args))
            try:code=child.wait(timeout=timeout_seconds)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=args,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out)
        assert code==0 and not timeout and source_snapshot(R)==current,p
        return ref(p/'outcome.json')
    print('BUILD Release world-owned pricing',flush=True)
    unit_build=process(['cmake','--build','build/desktop-msvc','--config','Release','--target',*targets,'--parallel','8'],B/'unit-build',1200)
    rows=[]
    archive=B/'tested-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',archive)
    for label,selector in [('pricing','--boundary-repair-owner-pricing'),('exact','--boundary-repair-envelope'),('common','--column-record-birth-source'),('lifecycle','--column-record-source-lifecycle')]:
        path=B/label
        result=process([str(archive),selector,str(path/'raw.json')],path,1200)
        raw=read(path/'raw.json');assert raw['status'].startswith('PASS') and 'exception' not in raw
        rows.append(dict(case=label,selector=selector,executable=ref(archive),raw=ref(path/'raw.json'),outcome=result))
        write(B/'checkpoint.json',dict(completed=len(rows),passed=len(rows),last=label));print('PASS '+label,flush=True)
    print('BUILD canonical Release provenance',flush=True)
    canonical=process([sys.executable,'-B','tools/release_build_with_provenance.py'],B/'canonical-build',2400)
    for source,name in [(R/'bin/Cubatarium.exe','tested-Cubatarium.exe'),(R/'build/desktop-msvc/release-provenance.json','release-provenance.json')]:shutil.copy2(source,B/name)
    validate_record(read(B/'release-provenance.json'),current,B/'tested-Cubatarium.exe')
    write(B/'summary.json',dict(status='PASS_M05_C03_PRICING4_AND_CANONICAL_BUILD_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),unit_build=unit_build,rows=rows,canonical_build=canonical,canonical_executable=ref(B/'tested-Cubatarium.exe'),provenance=ref(B/'release-provenance.json'),C03_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False));print('PASS canonical Release provenance',flush=True)


if __name__=='__main__':main()
