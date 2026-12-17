"""Selected mixed Full/Flat changed producers/consumers:38 positives and356 cutoffs."""
import copy,hashlib,json,os,runpy,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
H=R/'build/desktop-msvc/s4-blockmerge-source';D=R/'docs/streaming';B=H/'n14-m05-c04-affected356-r1'
callback=runpy.run_path(str(Path(__file__).with_name('b05_callback120_resume.py')))
physical=runpy.run_path(str(R/'tools/b05_current_refusal_check.py'))
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):p=Path(p);a=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(a).hexdigest(),bytes=len(a))
def main():
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    cp=D/'S4_02_M05_C04_AFFECTED356_CONTRACT_2026_12_12.json';c=read(cp);s=source_snapshot(R)
    q=read(c['current_calibration']['path']);assert q['source']==s
    validate_record(read(H/'n14-m05-c04-current-dependency-r1/release-provenance.json'),s,R/'bin/Cubatarium.exe')
    exe=q['membership'][0]['executable'];assert ref(exe['path'])==exe
    cs=read(c['callback_contract']['path'])['rows'];ps=[x for x in read(c['physical_contract']['path'])['cases'] if x['index']<38]
    assert len(cs)==31 and len(ps)==7
    cases=[dict(family='callback',spec=x) for x in cs]+[dict(family='physical',spec=x) for x in ps]
    B.mkdir(exist_ok=False);write(B/'registration.json',dict(contract=ref(cp),driver=ref(__file__),source=s,executable=exe,cases=cases,head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip()))
    def process(case,prefix):
        spec=case['spec'];i=spec['index'];family=case['family'];p=B/('positives' if prefix<0 else 'refusals')/spec['id']/str(prefix);p.mkdir(parents=True,exist_ok=False)
        option=spec['option'] if family=='callback' else '--column-coordinator-'+('physical-writer' if i<36 else 'pipeline-writer')
        command=[exe['path'],option,str(i),str(prefix),str(p/'raw.json')];env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1' if (i==1 if family=='callback' else i in (6,8,37)) else '0'
        assert ref(exe['path'])==exe;start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        o=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',o)
        raw=read(p/'raw.json') if (p/'raw.json').exists() else {};error=None
        try:
            assert code==0 and not timeout and 'exception' not in raw
            if prefix<0:
                old=spec['current_request_sizes'] if family=='callback' else spec['request_sizes'];sizes=raw['request_sizes'];assert len(old)==len(sizes)
                assert all(a==b or (a,b)==(24,32) for a,b in zip(old,sizes))
                if family=='callback':
                    adapted=copy.deepcopy(spec);adapted['current_request_sizes']=sizes;adapted['original_request_sizes']=sizes;callback['positive'](adapted,raw,o)
                else:assert raw['status'].startswith('PASS') and raw['consumer']['complete'] and raw['selected_case']==i and raw['selected_prefix']==-1 and raw['physical_seconds']<=10
            elif family=='callback':callback['assess'](case['current_spec'],prefix,raw,o)
            else:assert all(physical['assess'](case['current_spec'],prefix,raw,code,timeout).values())
        except (AssertionError,KeyError,ValueError) as exc:error=repr(exc)
        row=dict(id=spec['id'],index=i,family=family,prefix=prefix,raw=ref(p/'raw.json') if raw else None,outcome=ref(p/'outcome.json'),passed=error is None,error=error)
        print(('PASS' if error is None else 'FAIL')+' '+family+' '+spec['id']+'/'+str(prefix),flush=True);return row,raw
    positives=[];rows=[]
    def finish(status):
        frozen=source_snapshot(R)==s and ref(exe['path'])==exe
        write(B/'summary.json',dict(status=status,registration=ref(B/'registration.json'),positives=positives,rows=rows,frozen=frozen,C04_complete=False));assert frozen
    for case in cases:
        row,raw=process(case,-1);positives.append(row)
        if not row['passed']:finish('STOPPED_AT_FIRST_CALIBRATION_FAILURE');return 1
        current=copy.deepcopy(case['spec']);current['current_request_sizes']=raw['request_sizes'];current['request_sizes']=raw['request_sizes'];case['current_spec']=current
    write(B/'calibration.json',dict(positives=positives,cases=cases));assert source_snapshot(R)==s
    for case in cases:
        cutoffs=case['spec']['all_current_cutoffs'] if case['family']=='callback' else case['spec']['cutoffs']
        for prefix in cutoffs:
            row,raw=process(case,prefix);rows.append(row);write(B/'checkpoint.json',dict(completed=len(rows),total=356,last=row))
            if not row['passed']:finish('STOPPED_AT_FIRST_AFFECTED_REFUSAL_FAILURE');return 1
    assert len(rows)==356;finish('PASS_EXECUTED_AFFECTED356_REQUIRES_INDEPENDENT_JOIN');return 0
if __name__=='__main__':raise SystemExit(main())
