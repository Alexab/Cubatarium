"""Check the registered World_261 frame against the MSVC queue envelope."""
import hashlib
import json
from pathlib import Path as P

if not __debug__:
    raise RuntimeError("Enable assertions")
d=P(__file__).resolve().parents[1]
def read(p):
    return json.loads(p.read_text(encoding="utf-8-sig"))
def ref(p):
    return dict(path=str(p.resolve()),sha256=hashlib.sha256(p.read_bytes()).hexdigest(),bytes=p.stat().st_size)

b=P(read(d/'S4_02_A09_ACTOR_SOURCES_2026_12_13.json')['artifacts'])
import sys

from a09_dynamic_stores import join
q=b/'native'
report=read(q/'desktop-normal-shutdown.json')
a=report['dynamic_mesh_storage']['actors']
smoke=read(q/'smoke-verdict.json')
print(smoke['status'],[(k,v['status']) for k,v in smoke['components'].items()])
assert smoke['status']=='UNTESTED' and all(smoke['components'][k]['status']=='PASS' for k in ('startup','normal_shutdown','runtime'))
assert ref(q/'config.original.json')['sha256']==read(d/'S4_02_A09_ACTOR_SOURCES_NATIVE_2026_12_13.json')['config']['sha256']
dynamic=join(report)
f=a['frame_sources']
sources=('rigid','sprite','gltf','bone','worn','held','world_item')
n=sum(f[k] for k in sources)
assert n==f['request_upper'] and n>=f['submitted']>=a['draw_requests']>=len(a['queued'])
def bytes_for(c):return c*216+39*(c>=19)
c=f['initial_capacity']
peak=bytes_for(c)
while c<n:
 old=c;c=max(c+1,c*3//2);peak=bytes_for(old)+bytes_for(c)
flush=bytes_for(c)+(216*((n+1)//2) if n>36 else 0)
assert [c,peak,flush]==[f[k] for k in ('capacity_upper','push_upper_bytes','flush_upper_bytes')]
assert a['after_one_append']['retained_bytes']+a['sort_scratch_upper_bytes']<=flush
print(f,dynamic['actors'])
assert all(smoke['components'][k]['status']=='PASS' for k in ('observation','build_provenance'))
test=(b/'test.log').read_text(errors='replace')
assert '100% tests passed' in test and 'queue sources: 7 families' in test
assert test.count('sort n=')==33 and test.count('growth n=')==14
result=dict(frame=f, retained=a["draw_requests"], dynamic=dynamic,
            observed=[k for k in sources if f[k]], absent=[k for k in sources if not f[k]],
            verdict=smoke["status"], evidence=[ref(q/k) for k in ('smoke-verdict.json','desktop-normal-shutdown.json','route.json')])
(b/'source-join.json').write_text(json.dumps(result,indent=2),encoding='utf8')
