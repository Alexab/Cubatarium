"""K05 current Release native producer controls with original B05 readers."""
import copy,json,os,runpy,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';D=R/'docs/streaming'
base=runpy.run_path(str(Path(__file__).with_name('b05_native57_run.py')))
reader=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')))
read,write,ref,snapshot,validate,world=(base[k] for k in ('read','write','ref','source_snapshot','validate_record','world_fingerprint'))
B=H/'n14-m06-k05-aggregate-r1'
def main():
    cp=D/'S4_02_M06_K05_AGGREGATE_2026_12_12.json';contract=read(cp);current=snapshot(R)
    assert read(Path(contract['inputs'][0]['path']))['source_sha256']==current['sha256']
    record=read(R/'build/desktop-msvc/release-provenance.json');validate(record,current,R/'bin/Cubatarium.exe')
    config=R/'bin/config.json';original=config.read_bytes();source=R/contract['world']
    assert ref(config)['sha256']==contract['original_config_sha256'] and world(source)==contract['source_world_sha256']
    assert not (R/'bin/.engine-smoke.lock').exists()
    membership=H/'b05-c07-predecessor-release-r1/native57-dependency-decisions.json'
    specs=[s for s in read(membership)['rows'] if s['id'] in contract['native_current']];assert len(specs)==2
    B.mkdir(exist_ok=False)
    for src,name in [(R/'bin/Cubatarium.exe','tested-Cubatarium.exe'),(R/'build/desktop-msvc/release-provenance.json','release-provenance.json'),(config,'config.original.json')]:shutil.copy2(src,B/name)
    write(B/'registration.json',dict(contract=ref(cp),membership=ref(membership),driver=ref(__file__),original_native_reader=ref(Path(__file__).with_name('b05_native57_verify.py')),source=current,executable=ref(B/'tested-Cubatarium.exe'),provenance=ref(B/'release-provenance.json'),selected_cases=specs))
    def process(command,p,limit,env=None):
        p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'process.json',out);return out
    reader['evaluate'].__globals__['B']=B;rows=[]
    for spec in specs:
        assert snapshot(R)==current and config.read_bytes()==original and not (R/'bin/.engine-smoke.lock').exists()
        p=B/spec['id'];run=p/'run';payload=json.loads(original);payload['render']['lighting_mode']=spec['profile']
        command=[sys.executable,'-B','tools/engine_smoke_run.py','--world',source.name,'--artifacts',str(run),'--startup-only','--normal-shutdown','--probe-generation-shutdown','--probe-column-record-writers','--column-record-writer-case',spec['selector'],'--fixture-scene','open-sky-plane','--minimum-chunks','16','--render-distance','4','--fly-seconds','300','--idle-seconds','5','--stop-seconds','20','--process-timeout','220']
        if spec['profile']=='flat':command.append('--force-cpu-backends')
        env=os.environ.copy()
        for key in ('CUBA_TRACE_CHUNK','CUBA_TRACE_DIRTY_OWNER','CUBATARIUM_G03_ALLOCATION_DIAGNOSTIC','CUBATARIUM_RELIGHT_AUDIT','CUBA_WORLD_COLUMN_SOURCE_TRACE','CUBA_WORLD_COLUMN_SAVE_TRACE'):env.pop(key,None)
        print('RUN '+spec['id'],flush=True)
        try:
            config.write_bytes((json.dumps(payload,indent=2)+'\n').encode());out=process(command,p,360,env)
        finally:config.write_bytes(original)
        restored=config.read_bytes()==original and world(source)==base['WORLD'] and not (R/'bin/.engine-smoke.lock').exists()
        write(p/'restoration.json',dict(status='PASS' if restored else 'FAIL',config=ref(config),source_world_sha256=world(source),lease_absent=not (R/'bin/.engine-smoke.lock').exists()));assert restored
        paths=[run/'smoke-verdict.json',run/'record-writer-probe/report.json',run/'route.json'];smoke,probe,route=map(read,paths)
        row=dict(id=spec['id'],selector=spec['selector'],profile=spec['profile'],group=spec['group'],status='PASS_CURRENT_AFFECTED_NATIVE_CASE',errors=[],process=ref(p/'process.json'),restoration=ref(p/'restoration.json'),artifacts=[ref(x) for x in paths],mandatory_components={k:smoke['components'][k] for k in base['MANDATORY']},whole_smoke_status=smoke['status'])
        reader['evaluate'](row,spec,record);assert snapshot(R)==current;validate(record,current,R/'bin/Cubatarium.exe')
        write(p/'qualification.json',row);rows.append(row);write(B/'checkpoint.json',dict(completed=len(rows),rows=rows));print('PASS '+spec['id'],flush=True)
    write(B/'full-flat.json',rows)
    s=current;ctx={'base':base}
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
    write(B/'o37.json',row)
    print('PASS K05 native Full Flat O37')
if __name__=='__main__':main()
