"""Finite preregistered callback108+12 refusal/physical recovery batch."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
D=R/'docs/streaming'
B=R/'build/desktop-msvc/s4-blockmerge-source/b05-current-callback120-r1'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,x):Path(p).write_text(json.dumps(x,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))
def verify(x):
    assert ref(x['path'])==x,x['path']
    return Path(x['path'])


def assess(spec,prefix,v,o):
    assert o['exit_code']==0 and not o['timeout']
    assert v['selected_case']==spec['index'] and v['selected_prefix']==prefix
    assert v['request_sizes'][:prefix+1]==spec['current_request_sizes'][:prefix+1]
    assert 'exception' not in v and all(v[k] is True for k in ('passed','common_source_before_node','semantic_source_before_node','data_preserved','same_input_retry_complete','hot_source_preserved','mask_union_preserved'))
    f=v['refusal']
    assert f['ordinary_refusals']>0 and f['prefix']==prefix
    assert all(f[k] for k in ('accepted_data_preserved','accepted_target_debt_preserved_before_retry','accepted_intents_preserved_before_retry'))
    for before,after in [('observed_record_debt','record_debt_after_refusal'),('observed_peer_debt','peer_debt_after_refusal'),('observed_overlay_debt','overlay_debt_after_refusal')]:
        assert int(f.get(before,0)) & int(f.get(after,0)) == int(f.get(before,0))
    pub=v['publication_after'];target=pub['target_demand']
    assert pub['current_publication'] and pub['drawable'] and pub['current_inputs']
    assert target['face_mask']==0 and target['published_coverage']>=target['desired_coverage']
    assert v['actual_gl']['major']>=3 and v['actual_gl']['query_error']==0
    i=spec['index']
    if i==1:assert v['profile']=='flat' and pub['binding_installed'] is False
    else:assert pub['settled'] and pub['live_binding']
    if i in (0,1,3,4):assert v['continuation_prerequisites']['terrain_complete'] and target['delivery_owners']['held'] is False
    if i in (10,11):assert v['peer_edits_preserved']
    if i in (12,20,28):
        c=v['consumer'];assert c['record_present'] is False and c['demand_present'] is False and c['queue']==0


def main():
    contract_path=D/'S4_02_B05_C08_CALLBACK120_CONTRACT_2026_12_11.json'
    contract=read(contract_path)
    # Keep GL execution serialized and continue only after a verified terminal
    # physical25 result. The orchestration session must also have terminated.
    native=read(B.parent/'b05-c07-current-native57-r1/physical25-summary.json')
    assert native['status']=='PASS_CURRENT_AFFECTED_NATIVE_BATCH' and len(native['rows'])==25
    assert not (R/'bin/.engine-smoke.lock').exists()
    snapshot=source_snapshot(R)
    assert not subprocess.check_output(['git','diff','88ace1561ef8b30c430a8a6953c8ea005d50627a','--','src','cmake','CMakeLists.txt','vcpkg.json','vcpkg-configuration.json'],cwd=R,text=True).strip()
    positive=read(verify(contract['current_positive_summary']))
    original=read(verify(contract['original_membership']))
    assert len(original['cases'])==len(contract['rows'])==31
    assert sum(len(s['original_cutoffs']) for s in contract['rows'])==108
    assert sum(len(s['additional_cutoffs']) for s in contract['rows'])==12
    exe=verify(positive['executable']);B.mkdir(exist_ok=False)
    shutil.copy2(exe,B/'tested-world-owned-storage.exe');exe=B/'tested-world-owned-storage.exe'
    write(B/'registration.json',dict(contract=ref(contract_path),driver=ref(__file__),source=snapshot,executable=ref(exe)))
    rows=[]
    for spec in contract['rows']:
        verify(spec['current_positive']);verify(spec['current_outcome'])
        for prefix in spec['all_current_cutoffs']:
            p=B/spec['id']/str(prefix);p.mkdir(parents=True,exist_ok=False);raw=p/'raw.json'
            env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1' if spec['index']==1 else '0'
            command=[str(exe),spec['option'],str(spec['index']),str(prefix),str(raw)]
            start=time.monotonic();timeout=False
            with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
                child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
                try:code=child.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    timeout=True;child.kill();code=child.wait(timeout=15)
            o=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
            write(p/'outcome.json',o);error=None
            try:assess(spec,prefix,read(raw),o)
            except (AssertionError,KeyError,ValueError,OSError) as exc:error=repr(exc)
            row=dict(id=spec['id'],index=spec['index'],prefix=prefix,original=prefix in spec['original_cutoffs'],status='PASS' if error is None else 'FAIL',error=error,outcome=ref(p/'outcome.json'),raw=ref(raw) if raw.exists() else None)
            rows.append(row)
            write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['status']=='PASS' for x in rows),last=row))
            print(row['status']+' '+spec['id']+'/'+str(prefix),flush=True)
            if error is not None:break
        if error is not None:break
    frozen=source_snapshot(R)==snapshot and ref(exe)['sha256']==positive['executable']['sha256']
    okay=frozen and len(rows)==120 and all(x['status']=='PASS' for x in rows)
    write(B/'summary.json',dict(status='PASS_CURRENT_CALLBACK120_ORIGINAL108_AND_ADDITIONAL12' if okay else 'FAIL_OR_INCOMPLETE_CALLBACK120',registration=ref(B/'registration.json'),rows=rows,frozen=frozen,B05_complete=False,C08_complete=False,full_S0_S6_complete=False))
    raise SystemExit(0 if okay else 2)


if __name__=='__main__':main()
