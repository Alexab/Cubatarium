"""Frozen C03->current coverage bridge,serialized after all282 ingress refusals."""
import hashlib,json,os,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-c04-current-dependency-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):p=Path(p);a=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(a).hexdigest(),bytes=len(a))
def main():
    assert read(H/'n14-m05-c04-ingress-refusal-r1/summary.json')['status']=='EXECUTED_ALL282_REQUIRES_INDEPENDENT_JOIN'
    s=source_snapshot(R);q=read(H/'n14-m05-c04-ingress-refusal-calibration-r1/independent-verification.json');assert s==q['source']
    cp=R/'docs/streaming/S4_02_M05_C04_CURRENT_DEPENDENCY_CONTRACT_2026_12_12.json';c=read(cp)
    prior=read(c['prior_baseline']['path']);old={int(Path(x['raw']['path']).parent.name[1:])-1:x for x in prior['rows'] if Path(x['raw']['path']).parent.name.startswith('O')}
    exe=q['membership'][0]['executable'];assert ref(exe['path'])==exe;B.mkdir(exist_ok=False)
    write(B/'registration.json',dict(source=s,contract=ref(cp),driver=ref(__file__),executable=exe,head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip()))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    def process(command,p,limit):
        p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        v=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',v)
        assert code==0 and not timeout;return v
    rows=[]
    for i in c['indices']:
        assert ref(exe['path'])==exe;p=B/('O%02d'%(i+1));process([exe['path'],'--column-coordinator-coverage-writer',str(i),'-1',str(p/'raw.json')],p,1200)
        raw=read(p/'raw.json');assert raw['status'].startswith('PASS');oldraw=read(old[i]['raw']['path'])
        for key in ('before','first','after','consumer','frame_between','operation_steps','hot_birth_preserved','record_node_requests','request_sizes'):assert raw.get(key)==oldraw.get(key),key
        rows.append(dict(index=i,raw=ref(p/'raw.json'),outcome=ref(p/'outcome.json'),prior=old[i]['raw']));print('PASS coverage '+str(i),flush=True)
    assert source_snapshot(R)==s
    write(B/'coverage-summary.json',dict(registration=ref(B/'registration.json'),rows=rows))
    process([sys.executable,'-B','tools/release_build_with_provenance.py'],B/'canonical-build',2400);assert source_snapshot(R)==s
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json');shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
    write(B/'summary.json',dict(status='PASS_CURRENT_COVERAGE13_CANONICAL_REQUIRES_SOURCE_BRIDGE',registration=ref(B/'registration.json'),rows=rows,canonical_build=ref(B/'canonical-build/outcome.json'),provenance=ref(B/'release-provenance.json'),canonical_executable=ref(B/'tested-Cubatarium.exe'),C04_complete=False))
if __name__=='__main__':main()
