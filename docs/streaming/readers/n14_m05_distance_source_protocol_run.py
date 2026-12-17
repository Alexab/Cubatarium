"""Current eight-target package plus compatibility extension of input observation."""
from pathlib import Path
import runpy

ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_policy_distance_run.py')))
R=ctx['R'];H=ctx['H'];B=H/'n14-m05-distance-source-protocol-r1';prior=H/'n14-m05-policy-distance-r1';original_write=ctx['write']
def write(path,value):
    if path==B/'registration.json':
        value=dict(value,adapter=ctx['ref'](__file__),parent_policy_contract=value['contract'],contract=ctx['ref'](R/'docs/streaming/S4_02_M05_C02_DISTANCE_SOURCE_PROTOCOL_CONTRACT_2026_12_11.json'),prior_policy_verification=ctx['ref'](prior/'independent-verification.json'),prior_policy_witness=ctx['ref'](prior/'committed-progress-witness.json'))
    original_write(path,value)
ctx['main'].__globals__.update(B=B,write=write)
ctx['main']()
