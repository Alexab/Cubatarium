"""Continue original native57 GPU32 on refreshed test-only canonical provenance."""
from pathlib import Path
import runpy
import sys

R=Path(__file__).resolve().parents[3]
ctx=runpy.run_path(str(Path(__file__).with_name('b05_native57_run.py')))
H=R/'build/desktop-msvc/s4-blockmerge-source'
B=H/'b05-c07-current-native57-r2'
proof=H/'b05-test-only-dependency-join-r1/verification.json'
join=ctx['read'](proof)
assert join['status']=='PASS_TEST_ONLY_SOURCE_DELTA_NATIVE25_NATIVE15_PHYSICAL817_DEPENDENCY_REUSE'
assert join['current_source']==ctx['source_snapshot'](R)
assert ctx['ref'](join['new_executable']['path'])==join['new_executable']
assert ctx['ref'](R/'bin/Cubatarium.exe')['sha256']==join['new_executable']['sha256']
assert sys.argv[1:] == ['gpu32']
original_write=ctx['write']


def write(path,value):
    if path==B/'registration.json':
        value=dict(value,adapter=ctx['ref'](__file__),test_only_dependency_join=ctx['ref'](proof),continuation_contract=ctx['ref'](R/'docs/streaming/S4_02_B05_C07_GPU32_CONTINUATION_2026_12_11.json'))
    original_write(path,value)


ctx['main'].__globals__.update(B=B,write=write)
ctx['main']()
