"""One actual physical baseline per registered ingress; classify effects after all4."""
import hashlib,json,os,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c05-terminal-cancel-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):p=Path(p);b=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))
def main():
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    cp=R/'docs/streaming/S4_02_M05_C05_TERMINAL_CANCEL_CONTRACT_2026_12_12.json';c=read(cp);s=source_snapshot(R)
    B.mkdir(exist_ok=False);write(B/'registration.json',dict(source=s,contract=ref(cp),amendment=ref(R/'docs/streaming/S4_02_M05_C05_INDEPENDENT_LIGHT_INPUT_AMENDMENT_2026_12_12.json'),driver=ref(__file__),head=subprocess.check_output(['git','rev-parse','HEAD'],text=True).strip()))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    def process(command,p,limit=1200):
        assert source_snapshot(R)==s;p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        v=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',v);assert source_snapshot(R)==s
        return v
    print('BUILD Release surviving lifecycle fixture',flush=True)
    build=process(c['build'],B/'build');assert build['exit_code']==0 and not build['timeout']
    exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe);rows=[]
    for spec in c['cases']:
        spec=dict(spec,id=spec['case']+'-'+spec['profile'])
        p=B/spec['id'];v=process([str(exe),'--boundary-repair-surviving-lifecycle',spec['case'],spec['profile'],str(p/'raw.json')],p)
        raw=read(p/'raw.json') if (p/'raw.json').exists() else {}
        rows.append(dict(id=spec['id'],executable=ref(exe),outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json') if raw else None,stage=raw.get('stage'),status=raw.get('status'),branch_gate=raw.get('branch_gate')))
        write(B/'checkpoint.json',dict(completed=len(rows),last=spec['id'],rows=rows));print(spec['id']+' '+str(raw.get('stage'))+' '+str(raw.get('status')),flush=True)
    write(B/'summary.json',dict(status='MEASURED_C05_SURVIVING12_REQUIRES_PRECONDITION_AND_EFFECT_CLASSIFICATION',registration=ref(B/'registration.json'),build=ref(B/'build/outcome.json'),rows=rows,canonical_game_current_source_qualified=False,C05_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False))

    assert all(x['status'].startswith('PASS') for x in rows)
    print('BUILD canonical desktop Release',flush=True)
    canonical=process([sys.executable,'-B','tools/release_build_with_provenance.py'],B/'canonical-build',2400)
    assert canonical['exit_code']==0 and not canonical['timeout']
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json')
    shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
    write(B/'canonical-summary.json',dict(build=ref(B/'canonical-build/outcome.json'),provenance=ref(B/'release-provenance.json'),executable=ref(B/'tested-Cubatarium.exe')))
if __name__=='__main__':main()
