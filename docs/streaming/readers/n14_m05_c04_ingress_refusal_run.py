"""Execute every independently calibrated ingress prefix,stop on first new failure."""
import hashlib,json,os,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3];sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c04-ingress-refusal-r1'
P=B.with_name('n14-m05-c04-ingress-refusal-calibration-r1')
def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def write(p,v):Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):p=Path(p);a=p.read_bytes();return dict(path=str(p),sha256=hashlib.sha256(a).hexdigest(),bytes=len(a))
def main():
    assert not subprocess.check_output(['git','status','--porcelain'],cwd=R,text=True).strip()
    qualified=read(P/'independent-verification.json');assert qualified['status']=='PASS_SCOPED_C04_REAL_INGRESS_REQUEST_MEMBERSHIP282'
    s=source_snapshot(R);assert s==qualified['source'];B.mkdir(exist_ok=False)
    membership=[]
    for spec in qualified['membership']:
        assert ref(spec['executable']['path'])==spec['executable']
        for prefix in spec['cutoffs']:membership.append(dict(id=spec['id']+'-prefix'+str(prefix),case=spec['id'],prefix=prefix,positive=spec['positive'],executable=spec['executable'],original_requests=spec['requests'][:prefix+1]))
    assert len(membership)==282
    write(B/'registration.json',dict(status='REGISTERED_BEFORE_ALL282_REFUSAL_EXECUTIONS',source=s,calibration=ref(P/'independent-verification.json'),driver=ref(__file__),head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip(),membership=membership,process_timeout_seconds=1200,physical_timeout_seconds=10,C04_complete=False))
    rows=[];env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1'
    for spec in membership:
        assert source_snapshot(R)==s;p=B/spec['id'];p.mkdir(exist_ok=False)
        command=[spec['executable']['path'],'--boundary-repair-physical-ingress',spec['case'],str(spec['prefix']),str(p/'raw.json')]
        start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=1200)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        v=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',v)
        assert source_snapshot(R)==s
        raw=read(p/'raw.json') if (p/'raw.json').exists() else {}
        passed=code==0 and not timeout and raw.get('status','').startswith('PASS') and raw.get('ordinary_refusals',0)>0 and raw.get('recovery_complete') is True
        if passed:passed=raw['request_sizes'][:spec['prefix']+1]==spec['original_requests']
        rows.append(dict(id=spec['id'],raw=ref(p/'raw.json') if raw else None,outcome=ref(p/'outcome.json'),passed=passed,status=raw.get('status'),exception=raw.get('exception')))
        write(B/'checkpoint.json',dict(completed=len(rows),total=282,last=spec['id'],rows=rows));print(spec['id']+' '+str(raw.get('status'))+' '+str(passed),flush=True)
        if not passed:
            write(B/'summary.json',dict(status='STOPPED_AT_FIRST_NEW_REFUSAL_FAILURE',registration=ref(B/'registration.json'),rows=rows,remaining=282-len(rows),C04_complete=False));return 1
    write(B/'summary.json',dict(status='EXECUTED_ALL282_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),rows=rows,C04_complete=False));return 0
if __name__=='__main__':raise SystemExit(main())
