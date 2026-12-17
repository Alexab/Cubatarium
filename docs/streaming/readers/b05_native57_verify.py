"""Offline exact selected-case native57 joins; no GL, build or game launch."""
import copy
import hashlib
import json
from pathlib import Path
import sys

R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
from engine_gpu_repair_probe import validate_gpu_repair_report
from engine_trusted_sticky_probe import evaluate_trusted_sticky_report
B=R/'build/desktop-msvc/s4-blockmerge-source/b05-c07-current-native57-r1'
MANDATORY=['runtime','startup','observation','build_provenance','normal_shutdown','generation_shutdown','column_record_writers']
WORLD='122b3d40771a0042dfb84ac038a699f483acf79b5daed9456bcbe82b63d2570e'
CONFIG='b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93'


def read(p):return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def ref(p):
    p=Path(p);x=p.read_bytes()
    return dict(path=str(p),sha256=hashlib.sha256(x).hexdigest(),bytes=len(x))
def verify(x):
    assert ref(x['path'])==x,x['path']
    return Path(x['path'])


def evaluate(row,spec,record):
    assert row['id']==spec['id'] and row['selector']==spec['selector'] and row['profile']==spec['profile']
    assert row['status']=='PASS_CURRENT_AFFECTED_NATIVE_CASE' and not row['errors']
    smoke,probe,route=[read(verify(x)) for x in row['artifacts']]
    components=smoke['components']
    assert all(components[k]['status']=='PASS' for k in MANDATORY)
    assert not any(v.get('status')=='FAIL' for v in components.values())
    assert components['runtime']['exit_code']==0
    assert row['mandatory_components']=={k:components[k] for k in MANDATORY}
    assert components['build_provenance']['record_sha256']==ref(B/'release-provenance.json')['sha256']
    assert route['source_world_sha256']==WORLD and route['exe_sha256']==record['exe_sha256']
    assert row['whole_smoke_status']==smoke['status']
    assert all(probe[k]['complete'] is True for k in ('admission','repeat','consumer'))
    assert probe['B03_complete'] is False and probe['profile']==spec['profile']
    assert probe['application']['requested_profile']==probe['application']['active_pipeline']==spec['profile']
    assert probe['gl']['probed'] is True and probe['gl']['version'] and probe['gl']['renderer']
    if spec['selector']!='settled':assert probe['case']==spec['selector'] and probe['repeat_birth_unchanged'] is True
    if spec['group']=='g05':assert validate_gpu_repair_report(probe,spec['selector'],spec['profile'])
    if spec['group']=='trusted':assert evaluate_trusted_sticky_report(probe,spec['selector'],spec['profile'])['status']=='PASS'
    outcome=read(verify(row['process']))
    assert not outcome['timeout'] and outcome['seconds']<=360
    assert outcome['exit_code']=={'PASS':0,'UNTESTED':2}[smoke['status']]
    command=outcome['command']
    assert command[command.index('--column-record-writer-case')+1]==spec['selector']
    assert ('--force-cpu-backends' in command)==(spec['profile']=='flat')
    assert all(x in command for x in ('--startup-only','--normal-shutdown','--probe-generation-shutdown'))
    for k in ('stdout','stderr'):verify(outcome[k])
    restored=read(verify(row['restoration']))
    assert restored['status']=='PASS' and restored['source_world_sha256']==WORLD and restored['lease_absent']
    assert restored['config']['sha256']==CONFIG


def main():
    phase=sys.argv[1]
    assert phase in ('physical25','gpu32','all')
    registration=read(B/'registration.json')
    verify(registration['contract']);verify(registration['driver'])
    membership=read(verify(registration['membership']))['rows']
    assert len(membership)==len({x['id'] for x in membership})==57
    record=read(verify(registration['provenance']))
    snapshot=source_snapshot(R)
    assert snapshot==registration['source']
    validate_record(record,snapshot,verify(registration['executable']))
    validate_record(record,snapshot,R/'bin/Cubatarium.exe')
    summaries=[read(B/(name+'-summary.json')) for name in (['physical25','gpu32'] if phase=='all' else [phase])]
    rows=[row for s in summaries for row in s['rows']]
    expected=[x for x in membership if phase=='all' or (x['group']=='g05')==(phase=='gpu32')]
    assert len(rows)==len(expected) and {x['id'] for x in rows}=={x['id'] for x in expected}
    byid={x['id']:x for x in expected}
    for row in rows:evaluate(row,byid[row['id']],record)
    assert ref(R/'bin/config.json')['sha256']==CONFIG
    assert world_fingerprint(R/'bin/worlds/EngineSmoke_N12Qualification_20261204_r1')==WORLD
    assert not (R/'bin/.engine-smoke.lock').exists()
    negatives=[]
    for field,value in [('profile','invalid'),('selector','invalid'),('status','INCOMPLETE')]:
        bad=copy.deepcopy(rows[0]);bad[field]=value
        try:evaluate(bad,byid[rows[0]['id']],record)
        except (AssertionError,KeyError,ValueError):negatives.append(dict(field=field,rejected=True))
        else:raise AssertionError('unrejected reader mutation '+field)
    result=dict(status='PASS_INDEPENDENT_CURRENT_AFFECTED_NATIVE_'+phase.upper(),phase=phase,
                cases=[x['id'] for x in rows],registration=ref(B/'registration.json'),reader=ref(__file__),
                negative_controls=negatives,C07_complete=False,C08_complete=False,B05_complete=False,full_S0_S6_complete=False)
    output=B/(phase+'-independent-verification.json');assert not output.exists()
    output.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print(result['status'])


if __name__=='__main__':main()
