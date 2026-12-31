"""Frozen interest contribution and affected original retention Release check."""
import json,os,runpy,shutil,subprocess,sys,time
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c07_frozen_run.py')))
R,D,H,read,write,ref,snapshot,validate=(ctx[k] for k in ('R','D','H','read','write','ref','snapshot','validate'))
B=H/'n14-m06-k02-interest-r2'
def main():
    cp=D/'S4_02_M06_K02_INTEREST_CONTRACT_2026_12_12.json';contract=read(cp);source=snapshot(R);prior=read(R/'build/desktop-msvc/release-provenance.json')
    assert prior['source']['sha256']==read(D/'S4_02_M05_COMMITTED_ACCEPTANCE_2026_12_12.json')['source_sha256'];B.mkdir(exist_ok=False)
    write(B/'registration.json',dict(contract=ref(cp),driver=ref(__file__),fixture_access_addendum=ref(D/'S4_02_M06_K02_INTEREST_FIXTURE_ACCESS_ADDENDUM_2026_12_12.json'),prior_compile_failure=ref(H/'n14-m06-k02-interest-r1/build/outcome.json'),source=source,prior_source=prior['source'],head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip()))
    def process(command,p,limit=1200):
        assert snapshot(R)==source;p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out);assert snapshot(R)==source;return out
    print('BUILD Windows Release interest/source fixture',flush=True)
    out=process(['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8'],B/'build');assert out['exit_code']==0 and not out['timeout']
    exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe);rows=[]
    for label,route in [('interest','--column-interest-domain-bound'),('original-retention','--column-retention-owner-source')]:
        p=B/label;out=process([str(exe),route,str(p/'raw.json')],p);raw=read(p/'raw.json') if (p/'raw.json').exists() else {}
        rows.append(dict(id=label,route=route,outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json') if raw else None));write(B/'checkpoint.json',dict(rows=rows));print(label,out['exit_code'],raw.get('status'),flush=True)
        assert out['exit_code']==0 and not out['timeout'] and raw.get('status','').startswith('PASS') and 'exception' not in raw
    write(B/'summary.json',dict(status='PASS_CURRENT_INTEREST_AND_ORIGINAL_RETENTION_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),executable=ref(exe),rows=rows,K02_complete=False,M06_complete=False))
    print('BUILD canonical desktop Release provenance',flush=True);out=process([sys.executable,'-B','tools/release_build_with_provenance.py'],B/'canonical-build',2400);assert out['exit_code']==0 and not out['timeout']
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json');shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe');validate(read(B/'release-provenance.json'),source,B/'tested-Cubatarium.exe')
    write(B/'canonical-summary.json',dict(outcome=ref(B/'canonical-build/outcome.json'),provenance=ref(B/'release-provenance.json'),executable=ref(B/'tested-Cubatarium.exe')))
if __name__=='__main__':main()
