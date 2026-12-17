"""Current callback31+120 after the test-only continuation/report correction."""
import copy
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import time

R=Path(__file__).resolve().parents[3]
base=runpy.run_path(str(Path(__file__).with_name('b05_callback120_run.py')))
read,write,ref,verify=[base[k] for k in ('read','write','ref','verify')]
source_snapshot=base['source_snapshot']
D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source'
B=H/'b05-current-callback120-r2'


def assess(spec,prefix,v,o):
    # Preserve the old positive-only request_sizes schema. The separate new
    # field reports the existing before-attempt witness for refused prefixes.
    adapted=copy.deepcopy(v)
    adapted['request_sizes']=adapted['attempt_request_sizes']
    base['assess'](spec,prefix,adapted,o)


def positive(spec,v,o):
    assert o['exit_code']==0 and not o['timeout'] and 'exception' not in v
    assert v['selected_case']==spec['index'] and v['selected_prefix']==-1
    assert v['request_sizes']==v['attempt_request_sizes']==spec['current_request_sizes']
    assert v['request_sizes'][:len(spec['original_request_sizes'])]==spec['original_request_sizes']
    assert all(v[k] is True for k in ('passed','common_source_before_node','semantic_source_before_node','data_preserved','same_input_retry_complete','hot_source_preserved','mask_union_preserved'))
    pub=v['publication_after'];target=pub['target_demand']
    assert pub['current_publication'] and pub['drawable'] and pub['current_inputs']
    assert target['face_mask']==0 and target['published_coverage']>=target['desired_coverage']
    if spec['index']==1:assert pub['binding_installed'] is False
    else:assert pub['settled'] and pub['live_binding']
    if spec['index'] in (12,20,28):
        c=v['consumer'];assert c['record_present'] is False and c['demand_present'] is False and c['queue']==0


def main():
    build=read(H/'b05-callback120-continuation-fix-r1/build-outcome.json')
    snapshot=source_snapshot(R);assert snapshot==build['source']
    name='src/Test/ColumnCoordinatorActualWriterFixture.h'
    current=(R/name).read_text(encoding='utf-8')
    prior=subprocess.check_output(['git','show','88ace1561ef8b30c430a8a6953c8ea005d50627a:'+name],cwd=R).decode('utf-8').replace('\r\n','\n')
    assert current.replace('    out["attempt_request_sizes"]=sizes;\n','').replace('require(complete,"accepted original operation or unchanged-input retry before actual consumer observation");','require(prefix==-1&&complete,"accepted original positive before actual consumer observation");')==prior
    contract_path=D/'S4_02_B05_C08_CALLBACK120_CONTRACT_2026_12_11.json';contract=read(contract_path)
    assert len(contract['rows'])==31
    assert read(H/'b05-c07-current-native57-r1/physical25-summary.json')['status']=='PASS_CURRENT_AFFECTED_NATIVE_BATCH'
    assert not (R/'bin/.engine-smoke.lock').exists()
    B.mkdir(exist_ok=False);exe=B/'tested-world-owned-storage.exe'
    shutil.copy2(verify(build['executable']),exe)
    write(B/'registration.json',dict(contract=ref(contract_path),fix_contract=ref(D/'S4_02_B05_C08_CALLBACK120_CONTINUATION_FIX_2026_12_11.json'),driver=ref(__file__),original_driver=ref(Path(__file__).with_name('b05_callback120_run.py')),source=snapshot,executable=ref(exe),build=ref(H/'b05-callback120-continuation-fix-r1/build-outcome.json')))
    def execute(spec,prefix):
        p=B/('positives' if prefix<0 else 'refusals')/spec['id']/str(prefix);p.mkdir(parents=True,exist_ok=False)
        raw=p/'raw.json';env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1' if spec['index']==1 else '0'
        command=[str(exe),spec['option'],str(spec['index']),str(prefix),str(raw)]
        timeout=False;start=time.monotonic()
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
            try:code=child.wait(timeout=30)
            except subprocess.TimeoutExpired:timeout=True;child.kill();code=child.wait(timeout=15)
        o=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
        write(p/'outcome.json',o);error=None
        try:(positive if prefix<0 else assess)(spec,read(raw),o) if prefix<0 else assess(spec,prefix,read(raw),o)
        except (AssertionError,KeyError,ValueError,OSError) as exc:error=repr(exc)
        row=dict(id=spec['id'],index=spec['index'],prefix=prefix,original=prefix in spec['original_cutoffs'],status='PASS' if error is None else 'FAIL',error=error,outcome=ref(p/'outcome.json'),raw=ref(raw) if raw.exists() else None)
        write(p/'qualification.json',row)
        print(row['status']+' '+spec['id']+'/'+str(prefix),flush=True)
        return row
    positives=[];rows=[];okay=True
    for spec in contract['rows']:
        row=execute(spec,-1);positives.append(row)
        if row['status']!='PASS':okay=False;break
    write(B/'positive-summary.json',dict(status='PASS_CURRENT31_POSITIVES_ARRAYS_UNCHANGED' if okay else 'FAIL_POSITIVE',rows=positives))
    if okay:
        # Reuse the already executed current O01/0 by exact frozen source and
        # binary identity, then reassess its actual raw against the same gates.
        focus=H/'b05-callback120-continuation-fix-r1/O01-0/outcome.json';o=read(focus)
        assert o['executable']['sha256']==ref(exe)['sha256']
        v=read(verify(o['raw']));assess(contract['rows'][0],0,v,o)
        rows.append(dict(id='O01',index=0,prefix=0,original=True,status='PASS',error=None,outcome=ref(focus),raw=o['raw'],reused_current_focus=True))
        for spec in contract['rows']:
            for prefix in spec['all_current_cutoffs']:
                if spec['index']==0 and prefix==0:continue
                row=execute(spec,prefix);rows.append(row)
                write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['status']=='PASS' for x in rows),last=row))
                if row['status']!='PASS':okay=False;break
            if not okay:break
    frozen=source_snapshot(R)==snapshot and ref(exe)['sha256']==build['executable']['sha256']
    okay=okay and frozen and len(rows)==120
    write(B/'summary.json',dict(status='PASS_CURRENT_CALLBACK120_ORIGINAL108_AND_ADDITIONAL12' if okay else 'FAIL_OR_INCOMPLETE_CALLBACK120',registration=ref(B/'registration.json'),positive_summary=ref(B/'positive-summary.json'),rows=rows,frozen=frozen,reused_current_positions=1 if rows else 0,B05_complete=False,C08_complete=False,full_S0_S6_complete=False))
    raise SystemExit(0 if okay else 2)


if __name__=='__main__':main()
