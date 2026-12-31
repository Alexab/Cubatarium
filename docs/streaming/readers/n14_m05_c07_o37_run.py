"""One original O37 desktop GL4.3 launch at current canonical Release."""
import json,os,runpy,shutil,subprocess,sys,time
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c07_frozen_run.py')))
R,D,H,read,write,ref,snapshot,validate,world=(ctx[k] for k in ('R','D','H','read','write','ref','snapshot','validate','world'))
B=H/'n14-m05-c07-o37-r1'
def main():
    prior=H/'n14-m05-c07-frozen-r1';s=snapshot(R);assert read(prior/'registration.json')['source']==s
    config=R/'bin/config.json';original=config.read_bytes();source=R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1'
    assert ref(config)['sha256']==ctx['base']['CONFIG'] and world(source)==ctx['base']['WORLD'] and not (R/'bin/.engine-smoke.lock').exists()
    record=read(R/'build/desktop-msvc/release-provenance.json');validate(record,s,R/'bin/Cubatarium.exe');B.mkdir(exist_ok=False)
    for src,name in [(config,'config.original.json'),(R/'bin/Cubatarium.exe','tested-Cubatarium.exe'),(R/'build/desktop-msvc/release-provenance.json','release-provenance.json')]:shutil.copy2(src,B/name)
    write(B/'registration.json',dict(contract=ref(D/'S4_02_M05_C07_O37_CONTEXT_ADDENDUM_2026_12_12.json'),source=s,driver=ref(__file__),executable=ref(B/'tested-Cubatarium.exe'),provenance=ref(B/'release-provenance.json')))
    p=B/'native';p.mkdir();run=p/'run';payload=json.loads(original);payload['render']['lighting_mode']='full'
    command=[sys.executable,'-B','tools/engine_smoke_run.py','--world',source.name,'--artifacts',str(run),'--startup-only','--normal-shutdown','--probe-generation-shutdown','--probe-column-record-writers','--column-record-writer-case','coordinator-O37','--fixture-scene','open-sky-plane','--minimum-chunks','16','--render-distance','4','--fly-seconds','300','--idle-seconds','5','--stop-seconds','20','--process-timeout','220']
    env=os.environ.copy()
    for key in ('CUBA_TRACE_CHUNK','CUBA_TRACE_DIRTY_OWNER','CUBATARIUM_G03_ALLOCATION_DIAGNOSTIC','CUBATARIUM_RELIGHT_AUDIT','CUBA_WORLD_COLUMN_SOURCE_TRACE','CUBA_WORLD_COLUMN_SAVE_TRACE'):env.pop(key,None)
    start=time.monotonic();timeout=False
    try:
        config.write_bytes((json.dumps(payload,indent=2)+'\n').encode())
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=360)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
    finally:config.write_bytes(original)
    write(p/'process.json',dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log')))
    restored=config.read_bytes()==original and world(source)==ctx['base']['WORLD'] and not (R/'bin/.engine-smoke.lock').exists()
    write(p/'restoration.json',dict(status='PASS' if restored else 'FAIL',config=ref(config),source_world_sha256=world(source),lease_absent=not (R/'bin/.engine-smoke.lock').exists()));assert restored and snapshot(R)==s
    paths=[run/'smoke-verdict.json',run/'record-writer-probe/report.json',run/'route.json'];smoke,probe,route=map(read,paths)
    evaluator=runpy.run_path(str(Path(__file__).with_name('b05_native15_verify.py')));evaluator['assess'].__globals__['BASE']=B
    evaluated=evaluator['evaluate_pipeline_report'](probe,'coordinator-O37','full')
    row=dict(case='coordinator-O37',profile='full',status='PASS_SCOPED_CURRENT_NATIVE_CASE',errors=[],process=ref(p/'process.json'),restoration=ref(p/'restoration.json'),artifacts=[ref(x) for x in paths],mandatory_components={k:smoke['components'][k] for k in evaluator['MANDATORY']},wrapper_overall_status=smoke['status'],evaluator=evaluated)
    evaluator['assess'](row,record);assert probe['gl']['major']>=4 and probe['gl']['minor']>=3
    write(B/'summary.json',dict(status='PASS_CURRENT_C07_O37_NATIVE_GL43_SCOPE',registration=ref(B/'registration.json'),row=row,C07_complete=False,M05_complete=False,N14_complete=False));print('PASS current native O37 GL4.3')
if __name__=='__main__':main()
