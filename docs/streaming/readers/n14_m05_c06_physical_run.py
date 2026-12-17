"""One supplemental established C04 physical route; source and executable frozen."""
import json,os,runpy,shutil,subprocess,time
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_c06_source_run.py')))
R,read,write,ref,source_snapshot=[ctx[k] for k in ('R','read','write','ref','source_snapshot')]
B=R/'build/desktop-msvc/s4-blockmerge-source/n14-m05-c06-physical-route-r1'
def main():
    prior=ctx['B'];registration=read(prior/'registration.json');snapshot=source_snapshot(R);assert snapshot==registration['source']
    B.mkdir(exist_ok=False);exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(prior/'restored-world_owned_storage_test.exe',exe)
    amendment=R/'docs/streaming/S4_02_M05_C06_PHYSICAL_ROUTE_AMENDMENT_2026_12_12.json'
    write(B/'registration.json',dict(source=snapshot,driver=ref(__file__),amendment=ref(amendment),prior=ref(prior/'registration.json'),executable=ref(exe)))
    env=os.environ.copy();env['CUBATARIUM_FORCE_CPU']='0';command=[str(exe),'--column-coordinator-consumer-edit-halo','10','-1',str(B/'raw.json')];start=time.monotonic();timeout=False
    with (B/'stdout.log').open('wb') as stdout,(B/'stderr.log').open('wb') as stderr:
        child=subprocess.Popen(command,cwd=R,env=env,stdout=stdout,stderr=stderr);write(B/'running.json',dict(pid=child.pid,command=command))
        try:code=child.wait(timeout=1200)
        except subprocess.TimeoutExpired:
            timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
    write(B/'outcome.json',dict(command=command,pid=child.pid,environment={'CUBATARIUM_FORCE_CPU':'0'},exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(B/'stdout.log'),stderr=ref(B/'stderr.log')))
    assert source_snapshot(R)==snapshot and ref(exe)['sha256']==ref(prior/'restored-world_owned_storage_test.exe')['sha256']
    raw=read(B/'raw.json');print(code,raw.get('actual_current_drawable'),raw.get('status'))
if __name__=='__main__':main()
