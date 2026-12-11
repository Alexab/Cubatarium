"""Preserve first compile failure; retry after exact fixture key-type update."""
from pathlib import Path
import runpy
import shutil

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_coalescing_run.py')))
R=ctx['R'];old=ctx['B'];B=old.with_name('n14-m05-coalescing-r2')
failure=ctx['read'](old/'build/outcome.json')
assert failure['exit_code']==1 and not failure['timeout']
assert 'CoordinatorCoverageWriterCases.h(105,59): error C2664' in (old/'build/stdout.log').read_text(encoding='utf-8-sig')
assert not (old/'summary.json').exists()
B.mkdir(exist_ok=False);shutil.copy2(old/'baseline.json',B/'baseline.json')
original_write=ctx['write']
def write(path,value):
    if path==B/'registration.json':value=dict(value,adapter=ctx['ref'](__file__),prior_compile_failure=ctx['ref'](old/'build/outcome.json'),prior_registration=ctx['ref'](old/'registration.json'),correction='Existing coverage fixture queries exact f.target instead of legacy packed512; original criteria retained')
    original_write(path,value)
ctx['main'].__globals__.update(B=B,write=write)
ctx['main']()
