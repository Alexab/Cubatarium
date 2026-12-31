"""Finite real boundary source omission/restoration; preserves all raw failures."""
import hashlib,json,os,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c06-source-controls-r1'
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);b=p.read_bytes();return dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b))
def main():
    cp=R/'docs/streaming/S4_02_M05_C06_SOURCE_CONTROL_CONTRACT_2026_12_12.json';c=read(cp)
    source=R/'src/World/Streaming/ChunkEmergeCoordinator.cpp';original=source.read_bytes()
    marker=b'  const auto &store=world.GetColumnRecords();'
    assert original.count(marker)==1
    omitted=original.replace(marker,b'  if(kind==ColumnRecordProducerKind::CoordinatorFaceDebt||kind==ColumnRecordProducerKind::CoordinatorFaceMask)return {};\n'+marker,1)
    stable=source_snapshot(R)
    validate_record(read(R/'build/desktop-msvc/release-provenance.json'),stable,R/'bin/Cubatarium.exe')
    old=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c05-terminal-cancel-r1/tested-world_owned_storage_test.exe'
    assert ref(old)['sha256']==ref(R/'build/desktop-msvc/Release/world_owned_storage_test.exe')['sha256']
    B.mkdir(exist_ok=False);(B/'original-coordinator.cpp').write_bytes(original);(B/'omitted-coordinator.cpp').write_bytes(omitted)
    write(B/'registration.json',dict(contract=ref(cp),driver=ref(__file__),source=stable,head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip(),original=ref(B/'original-coordinator.cpp'),omitted=ref(B/'omitted-coordinator.cpp')))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1';expected=stable
    def process(command,p,limit=1200):
        assert source_snapshot(R)==expected;p.mkdir(exist_ok=False);start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out)
        assert source_snapshot(R)==expected
        return out
    build=['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','--parallel','8']
    rows=[]
    def cases(phase,exe):
        for selected in c['cases']:
            p=B/(phase+'-'+str(selected));out=process([str(exe),'--column-coordinator-record-writers-case',str(selected),'-1',str(p/'raw.json')],p)
            raw=read(p/'raw.json') if (p/'raw.json').exists() else {}
            rows.append(dict(phase=phase,case=selected,executable=ref(exe),source=expected['sha256'],outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json') if raw else None))
            write(B/'checkpoint.json',dict(rows=rows));print(phase,selected,out['exit_code'],raw.get('status'),flush=True)
    baseline=B/'baseline-world_owned_storage_test.exe';shutil.copy2(old,baseline);cases('baseline',baseline)
    try:
        source.write_bytes(omitted);expected=source_snapshot(R);write(B/'omitted-source.json',expected)
        print('BUILD omitted boundary producer Release',flush=True)
        out=process(build,B/'omission-build');assert out['exit_code']==0 and not out['timeout']
        exe=B/'omitted-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe);cases('omission',exe)
    finally:
        source.write_bytes(original);expected=stable
        assert source_snapshot(R)==stable
        write(B/'source-restoration.json',dict(source=ref(source),snapshot=stable,exact_bytes=source.read_bytes()==original))
    print('BUILD restored boundary producer Release',flush=True)
    out=process(build,B/'restoration-build');assert out['exit_code']==0 and not out['timeout']
    exe=B/'restored-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe);cases('restored',exe)
    checks=[]
    for label,route in [('contexts','--column-coordinator-source-contexts'),('lifecycle','--column-record-source-lifecycle'),('birth','--column-record-birth-source'),('pricing','--boundary-repair-owner-pricing'),('physical','--column-coordinator-consumer-peer-edit')]:
        p=B/label;command=[str(exe),route]+(['10','-1'] if label=='physical' else [])+[str(p/'raw.json')]
        out=process(command,p);raw=read(p/'raw.json') if (p/'raw.json').exists() else {}
        checks.append(dict(id=label,outcome=ref(p/'outcome.json'),raw=ref(p/'raw.json') if raw else None));print(label,out['exit_code'],raw.get('status'),flush=True)
    write(B/'summary.json',dict(status='MEASURED_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),rows=rows,checks=checks,C06_complete=False,M05_complete=False,N14_complete=False))
    print('BUILD canonical restored Release',flush=True)
    out=process([sys.executable,'-B','tools/release_build_with_provenance.py'],B/'canonical-build',2400);assert out['exit_code']==0 and not out['timeout']
    shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json');shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
    validate_record(read(B/'release-provenance.json'),stable,B/'tested-Cubatarium.exe')
    write(B/'canonical-summary.json',dict(outcome=ref(B/'canonical-build/outcome.json'),provenance=ref(B/'release-provenance.json'),executable=ref(B/'tested-Cubatarium.exe')))
if __name__=='__main__':main()
