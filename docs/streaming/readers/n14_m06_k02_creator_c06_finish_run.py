"""Missing C06 transition/lifecycle checks on the already frozen current Release."""
import hashlib
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path
R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
P=R/'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c06-j04-context-r1'
B=P.parent/'n14-m06-k02-creator-c06-finish-r1'

def ref(path):
    path=Path(path);data=path.read_bytes()
    return dict(path=str(path),bytes=len(data),sha256=hashlib.sha256(data).hexdigest())

def read(path):return json.loads(Path(path).read_text(encoding='utf-8-sig'))
def write(path,value):Path(path).write_text(json.dumps(value,indent=2)+'\n')

def main():
    B.mkdir(exist_ok=False);source=source_snapshot(R)
    assert read(P/'registration.json')['source']==source
    parent=read(P/'summary.json');assert ref(P/'tested-world_owned_storage_test.exe')==parent['executable']
    validate_record(read(P/'release-provenance.json'),source,R/'bin/Cubatarium.exe')
    exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(P/'tested-world_owned_storage_test.exe',exe)
    write(B/'registration.json',dict(source=source,head=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip(),
          parent=ref(P/'registration.json'),executable=ref(exe),contract=ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C06_FINISH_RECONCILIATION_CONTRACT_2026_12_12.json'),driver=ref(__file__)))
    rows=[]
    for label,route in [('bounds','--cooperative-terrain-bounds-source'),('direct','--cooperative-terrain-direct-source'),
                        ('worker','--cooperative-terrain-worker-source'),('handoff','--cooperative-terrain-handoff-source'),
                        ('lifecycle','--cooperative-terrain-lifecycle-source'),('core-context','--terrain-creator-context')]:
        assert source_snapshot(R)==source;directory=B/label;directory.mkdir();start=time.monotonic();timeout=False
        with (directory/'stdout.log').open('wb') as stdout,(directory/'stderr.log').open('wb') as stderr:
            command=[str(exe),route,str(directory/'raw.json')];child=subprocess.Popen(command,cwd=R,stdout=stdout,stderr=stderr)
            write(directory/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        write(directory/'outcome.json',dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(directory/'stdout.log'),stderr=ref(directory/'stderr.log')))
        assert source_snapshot(R)==source;assert code==0 and not timeout,(label,code,timeout)
        value=read(directory/'raw.json');print(label,value.get('status'),flush=True);assert value['status'].startswith('PASS') and 'exception' not in value
        rows.append(dict(id=label,raw=ref(directory/'raw.json'),outcome=ref(directory/'outcome.json')));write(B/'checkpoint.json',dict(rows=rows))
    validate_record(read(P/'release-provenance.json'),source,R/'bin/Cubatarium.exe')
    write(B/'summary.json',dict(status='PASS_C06_MISSING_CURRENT_ROUTES_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),executable=ref(exe),rows=rows,
          reused_current_release_provenance=ref(P/'release-provenance.json'),new_builds=0,new_native_runs=0,C06_complete=False,K02_complete=False))

if __name__=='__main__':main()
