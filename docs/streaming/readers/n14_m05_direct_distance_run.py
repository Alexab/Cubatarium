"""Frozen Release package for exact direct repair-distance predicates."""
from pathlib import Path
import runpy

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_run.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-direct-distance-r1');original_write=ctx['write']
def write(path,value):
    if path==B/'registration.json':
        value=dict(value,adapter=ctx['ref'](__file__),prior_arithmetic_contract=value['contract'],contract=ctx['ref'](R/'docs/streaming/S4_02_M05_C02_DIRECT_DISTANCE_CONTRACT_2026_12_11.json'))
    original_write(path,value)
ctx['main'].__globals__.update(B=B,write=write)
ctx['main']()
