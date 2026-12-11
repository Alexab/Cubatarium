"""Frozen existing Release executable: current C04 callbacks and durable-queue evidence."""
import json,hashlib,os,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c04-changed-node-refusals-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):p=Path(p);b=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))
def main():
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    cp=R/'docs/streaming/S4_02_M05_C04_CHANGED_NODE_REFUSALS_CONTRACT_2026_12_11.json';c=read(cp);s=source_snapshot(R)
    exe=c['existing_binary'];assert ref(exe['path'])==exe
    reg=read(c['existing_registration']['path']);assert ref(c['existing_registration']['path'])==c['existing_registration'] and reg['source']==s
    provenance=read(c['existing_canonical_provenance']['path']);assert ref(c['existing_canonical_provenance']['path'])==c['existing_canonical_provenance'];validate_record(provenance,s,R/'bin/Cubatarium.exe')
    B.mkdir(exist_ok=False);write(B/'registration.json',dict(source=s,contract=ref(cp),driver=ref(__file__),executable=exe,prior_registration=c['existing_registration'],canonical_provenance=c['existing_canonical_provenance'],head=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()))
    env=os.environ.copy();env.update(c['environment']);rows=[]
    for case in c['rows']:
        assert source_snapshot(R)==s;p=B/case['id'];p.mkdir(exist_ok=False)
        command=[exe['path'],case['selector'],*case['arguments'],str(p/'raw.json')];start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        result=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',result)
        raw=read(p/'raw.json') if (p/'raw.json').exists() else {};ok=code==0 and not timeout and str(raw.get('status','')).startswith('PASS') and 'exception' not in raw and source_snapshot(R)==s
        rows.append(dict(id=case['id'],outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json') if raw else None,passed=ok));write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['passed'] for x in rows),last=case['id'],rows=rows));print(('PASS ' if ok else 'FAIL ')+case['id'],flush=True)
        assert ok,p
    write(B/'summary.json',dict(status='PASS_C04_CHANGED_NODE_REFUSALS47_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),rows=rows,new_builds=0,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False));print('PASS changed-node47 frozen source',flush=True)
if __name__=='__main__':main()
