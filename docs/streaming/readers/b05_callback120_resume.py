"""Resume exact callback120 after a reader-only manual-outcome schema join."""
import copy
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import time

ctx=runpy.run_path(str(Path(__file__).with_name('b05_callback120_run_r2.py')))
R,D,H=[ctx[k] for k in ('R','D','H')]
read,write,ref,verify,assess,positive,source_snapshot=[ctx[k] for k in ('read','write','ref','verify','assess','positive','source_snapshot')]
B=H/'b05-current-callback120-r3'


def focus_outcome(o):
    assert o['status']=='PASS_FIXED_O01_0_REFUSAL_RETRY_AND_CURRENT_PHYSICAL_CONTINUATION'
    assert o['exit_code']==0 and 0<o['seconds']<30 and all(o['gates'].values())
    assert 'timeout' not in o  # Explicit original manual writer schema.
    return dict(o,timeout=False)


def main():
    snapshot=source_snapshot(R)
    registration=read(H/'b05-current-callback120-r2/registration.json')
    assert registration['source']==snapshot
    for key in ('contract','fix_contract','driver','original_driver','build'):verify(registration[key])
    contract=read(verify(registration['contract']));specs={x['index']:x for x in contract['rows']}
    summary=H/'b05-current-callback120-r2/positive-summary.json';pos=read(summary)
    assert pos['status']=='PASS_CURRENT31_POSITIVES_ARRAYS_UNCHANGED' and len(pos['rows'])==31
    assert {x['index'] for x in pos['rows']}==set(specs)
    for row in pos['rows']:
        o=read(verify(row['outcome']));v=read(verify(row['raw']))
        for key in ('stdout','stderr'):verify(o[key])
        positive(specs[row['index']],v,o)
    B.mkdir(exist_ok=False);exe=B/'tested-world-owned-storage.exe'
    shutil.copy2(verify(registration['executable']),exe)
    focus=H/'b05-callback120-continuation-fix-r1/O01-0/outcome.json';o=read(focus)
    assert o['executable']['sha256']==ref(exe)['sha256']
    for key in ('stdout','stderr'):verify(o[key])
    assess(specs[0],0,read(verify(o['raw'])),focus_outcome(o))
    rows=[dict(id='O01',index=0,prefix=0,original=True,status='PASS',error=None,outcome=ref(focus),raw=o['raw'],outcome_schema='fixed-focus-manual-v1',reused_current_focus=True)]
    write(B/'registration.json',dict(driver=ref(__file__),assessor=ref(Path(__file__).with_name('b05_callback120_run_r2.py')),prior_registration=ref(H/'b05-current-callback120-r2/registration.json'),reused_positive_summary=ref(summary),source=snapshot,executable=ref(exe),manual_focus_schema='Normal exit0 in <30 seconds plus all original strong gates; known manual record omits timeout. Original raw/outcome preserved; adapter only supplies known non-timeout outcome for the reader.'))
    okay=True
    for spec in contract['rows']:
        for prefix in spec['all_current_cutoffs']:
            if spec['index']==0 and prefix==0:continue
            p=B/spec['id']/str(prefix);p.mkdir(parents=True,exist_ok=False);raw=p/'raw.json'
            env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1' if spec['index']==1 else '0'
            command=[str(exe),spec['option'],str(spec['index']),str(prefix),str(raw)]
            start=time.monotonic();timeout=False
            with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
                child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr)
                try:code=child.wait(timeout=30)
                except subprocess.TimeoutExpired:timeout=True;child.kill();code=child.wait(timeout=15)
            o=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'))
            write(p/'outcome.json',o);error=None
            try:assess(spec,prefix,read(raw),o)
            except (AssertionError,KeyError,ValueError,OSError) as exc:error=repr(exc)
            row=dict(id=spec['id'],index=spec['index'],prefix=prefix,original=prefix in spec['original_cutoffs'],status='PASS' if error is None else 'FAIL',error=error,outcome=ref(p/'outcome.json'),raw=ref(raw) if raw.exists() else None)
            rows.append(row);write(B/'checkpoint.json',dict(completed=len(rows),passed=sum(x['status']=='PASS' for x in rows),last=row))
            print(row['status']+' '+spec['id']+'/'+str(prefix),flush=True)
            if error is not None:okay=False;break
        if not okay:break
    frozen=source_snapshot(R)==snapshot and ref(exe)['sha256']==registration['executable']['sha256']
    okay=okay and frozen and len(rows)==120
    write(B/'summary.json',dict(status='PASS_CURRENT_CALLBACK120_ORIGINAL108_AND_ADDITIONAL12' if okay else 'FAIL_OR_INCOMPLETE_CALLBACK120',registration=ref(B/'registration.json'),positive_summary=ref(summary),rows=rows,frozen=frozen,reused_positive_processes=31,reused_current_positions=1,new_refusal_processes=len(rows)-1,B05_complete=False,C08_complete=False,full_S0_S6_complete=False))
    raise SystemExit(0 if okay else 2)


if __name__=='__main__':main()
