"""One current real rejected-coverage recovery route,with two original cases."""
import os,runpy,shutil,subprocess,time
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c07_frozen_run.py')))
R,D,H,read,write,ref,snapshot=[ctx[k] for k in ('R','D','H','read','write','ref','snapshot')]
B=H/'n14-m05-c07-coordinator15-r1'
def main():
    s=snapshot(R);prior=H/'n14-m05-c07-frozen-r1';reg=read(prior/'registration.json');assert reg['source']==s
    B.mkdir(exist_ok=False);exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(prior/'tested-world_owned_storage_test.exe',exe)
    write(B/'registration.json',dict(contract=ref(D/'S4_02_M05_C07_COORDINATOR15_REUSE_CONTRACT_2026_12_12.json'),driver=ref(__file__),source=s,prior=ref(prior/'registration.json'),executable=ref(exe)))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='1';command=[str(exe),'--column-coordinator-coverage-recovery-controls',str(B/'raw.json')];start=time.monotonic();timeout=False
    with (B/'stdout.log').open('wb') as stdout,(B/'stderr.log').open('wb') as stderr:
        child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(B/'running.json',dict(pid=child.pid,command=command))
        try:code=child.wait(timeout=1200)
        except subprocess.TimeoutExpired:
            timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
    write(B/'outcome.json',dict(command=command,pid=child.pid,environment={'CUBATARIUM_FORCE_CPU':'1'},exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(B/'stdout.log'),stderr=ref(B/'stderr.log')))
    assert snapshot(R)==s and ref(exe)['sha256']==reg['unit_executable']['sha256']
    raw=read(B/'raw.json');print(code,raw.get('status'))
if __name__=='__main__':main()
