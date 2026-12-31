"""Bind the original offline native verifier to the GPU32 continuation archive."""
from pathlib import Path
import runpy
import sys

R=Path(__file__).resolve().parents[3]
ctx=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')))
B=R/'build/desktop-msvc/s4-blockmerge-source/b05-c07-current-native57-r2'
reg=ctx['read'](B/'registration.json')
for key in ('adapter','test_only_dependency_join','continuation_contract'):
    ctx['verify'](reg[key])
assert ctx['read'](reg['test_only_dependency_join']['path'])['current_source']==ctx['source_snapshot'](R)
assert sys.argv[1:]==['gpu32']
summary=ctx['read'](B/'gpu32-summary.json')
continuation=None
if 'continuation_registration' in summary:
    continuation=ctx['read'](ctx['verify'](summary['continuation_registration']))
    assert continuation['source']==reg['source']
    ctx['verify'](continuation['driver']);ctx['verify'](continuation['executable']);ctx['verify'](continuation['provenance'])
    assert continuation['executable']['sha256']==reg['executable']['sha256']
    assert continuation['provenance']['sha256']==reg['provenance']['sha256']
    interruption=ctx['read'](ctx['verify'](summary['interruption_recovery']))
    assert len(interruption['completed'])==summary['reused_current_cases']==11 and summary['new_current_cases']==21
    assert interruption['interrupted_case_full_verdict']=='INCOMPLETE_NO_NORMAL_SHUTDOWN_OR_PROCESS_EXIT_EVIDENCE'
ctx['main'].__globals__['B']=B
ctx['main']()
result=dict(status='PASS_GPU32_OFFLINE_VERIFIER_ADAPTER_AND_TEST_ONLY_SOURCE_JOIN',
            verification=ctx['ref'](B/'gpu32-independent-verification.json'),
            adapter=ctx['ref'](__file__),original_verifier=ctx['ref'](Path(__file__).with_name('b05_native57_verify.py')),
            source_join=reg['test_only_dependency_join'],C07_complete=False,B05_complete=False,C08_complete=False)
if continuation is not None:
    result['continuation_registration']=summary['continuation_registration']
    result['interruption_recovery']=summary['interruption_recovery']
(B/'gpu32-verifier-adapter.json').write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8')
