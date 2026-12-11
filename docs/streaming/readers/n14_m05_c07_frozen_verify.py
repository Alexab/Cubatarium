"""Current C07 route/native2 proof; enumerates unresolved native dependencies."""
import copy,hashlib,json,runpy,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];H=R/'build/desktop-msvc/s4-blockmerge-source';D=R/'docs/streaming';B=H/'n14-m05-c07-frozen-r1'
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
REFS={}
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def outcome(v,limit):
    assert not v['timeout'] and 0<v['seconds']<=limit
    verify(v['stdout']);verify(v['stderr'])
def main():
    assert not (B/'independent-verification.json').exists()
    summary=read(B/'summary.json');reg=linked(summary['registration']);contract=linked(reg['contract']);verify(reg['driver']);verify(reg['original_native_reader'])
    current=source_snapshot(R);assert current==reg['source'];record=linked(reg['provenance']);validate_record(record,current,verify(reg['executable']));validate_record(record,current,R/'bin/Cubatarium.exe');verify(reg['unit_executable'])
    c06reg=linked(reg['C06_registration']);c05reg=linked(reg['C05_registration']);assert c06reg['source']==c05reg['source']==current
    c06=read(D/'S4_02_M05_C06_COMMITTED_ACCEPTANCE_2026_12_12.json');c06proof=linked(c06['verification']);assert c06['C06_complete'] and c06['source_sha256']==current['sha256']
    for v in c06proof['references']:verify(v)
    witness=read(c06['required_committed_witness']);assert witness['receipt']==ref(D/'S4_02_M05_C06_COMMITTED_ACCEPTANCE_2026_12_12.json') and witness['source_sha256']==current['sha256']
    c05=read(D/'S4_02_M05_C05_COMMITTED_ACCEPTANCE_2026_12_12.json');proof05=linked(c05['verification']);assert c05['C05_complete'] and proof05['all_C05_gates_pass'] and proof05['source_sha256']==current['sha256'] and proof05['physical_cases']==22
    for v in proof05['refs']:verify(v)
    witness05=read(c05['required_committed_witness']);assert witness05['receipt']==ref(D/'S4_02_M05_C05_COMMITTED_ACCEPTANCE_2026_12_12.json')
    envelope=linked(summary['envelope']['raw']);unit=linked(summary['envelope']['process']);outcome(unit,1200);assert unit['exit_code']==0
    assert unit['command']==[reg['unit_executable']['path'],'--boundary-repair-envelope',summary['envelope']['raw']['path']]
    fixed=runpy.run_path(str(Path(__file__).with_name('n14_m05_coalescing_verify.py')))['fixed'];fixed(envelope)
    membership=linked(reg['membership']);specs={s['id']:s for s in membership['rows']};assert len(specs)==57
    evaluator=runpy.run_path(str(Path(__file__).with_name('b05_native57_verify.py')));evaluator['evaluate'].__globals__['B']=B
    assert {x['id'] for x in summary['native_rows']}==set(contract['native_current']) and len(summary['native_rows'])==2
    for row in summary['native_rows']:
        evaluator['evaluate'](row,specs[row['id']],record)
        out=linked(row['process']);outcome(out,360);linked(row['restoration'])
        for value in row['artifacts']:linked(value)
    assert ref(R/'bin/config.json')['sha256']==contract['original_config_sha256'] and (B/'config.original.json').read_bytes()==(R/'bin/config.json').read_bytes()
    assert world_fingerprint(R/contract['world'])==contract['source_world_sha256'] and not (R/'bin/.engine-smoke.lock').exists()
    # Existing logical rows remain explicit; accepted M04 evidence is retained,
    # while qualification at the changed M05 source needs a per-family proof.
    accepted=read(D/'S4_02_M04_B07_COMMITTED_ACCEPTANCE_2026_12_11.json');oldproof=linked(accepted['verification']);assert accepted['B07_complete']
    mapping=oldproof['dependency_mapping'];assert len(mapping)==len({x['id'] for x in mapping})==72
    selected={x['id']:x for x in summary['native_rows']};rows=[]
    for old in mapping:
        selected_row=selected.get(old['id']);profile=old['profile']
        if old['id'] in specs:family=specs[old['id']]['group'];selector=specs[old['id']]['selector']
        else:selector=old['id'];family='coordinator-pipeline' if selector in ('coordinator-O37','coordinator-O38') else 'coordinator-coverage'
        rows.append(dict(id=old['id'],family=family,profile=profile,selector=selector,prior_summary=old['prior_summary'],prior_process=old['prior_process'],prior_artifacts=old['prior_artifacts'],current_disposition='PASS_CURRENT_EXECUTION' if selected_row else 'PENDING_CHANGED_SOURCE_DEPENDENCY_PROOF_OR_TARGETED_EXECUTION',current_process=selected_row['process'] if selected_row else None))
    assert sum(x['current_disposition'].startswith('PENDING') for x in rows)==70
    names=subprocess.check_output(['git','diff','--name-only','ec07cde471888cdef1668b34c46ffbd15686e9d0','HEAD','--','src','tools','shaders','cmake','CMakeLists.txt'],cwd=R,text=True).splitlines()
    production=[p for p in names if not p.startswith('src/Test/')]
    for name in production:ref(R/name)
    family_table=[]
    for family in sorted({x['family'] for x in rows}):
        items=[x for x in rows if x['family']==family];family_table.append(dict(family=family,total=len(items),current=sum(x['current_disposition']=='PASS_CURRENT_EXECUTION' for x in items),pending=sum(x['current_disposition'].startswith('PENDING') for x in items)))
    table=dict(status='CURRENT2_PASS_OTHER70_EXPLICIT_DEPENDENCY_DECISIONS_PENDING',baseline_M04='ec07cde471888cdef1668b34c46ffbd15686e9d0',current_source=current['sha256'],changed_production_sources=production,families=family_table,rows=rows,rule='No historical native executable relabeled as current. Review changed arithmetic, exact XYZ coalescing, approach face mapping and reset queue retirement for actual selected producer/consumer path. Reuse requires concrete finite input-domain and source/dependency proof;otherwise run only affected rows. Accepted C02-C06 component proofs reused,not restarted. C07 cannot pass with pending rows. Final full N14 Release matrix remains M07.',C07_complete=False)
    write=lambda p,v:Path(p).write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
    tp=D/'S4_02_M05_C07_NATIVE_DEPENDENCY_TABLE_2026_12_12.json';assert not tp.exists();write(tp,table);ref(tp)
    controls=[]
    for field,value in [('profile','invalid'),('selector','invalid'),('status','INCOMPLETE')]:
        bad=copy.deepcopy(summary['native_rows'][0]);bad[field]=value
        try:evaluator['evaluate'](bad,specs[bad['id']],record)
        except (AssertionError,KeyError,ValueError):controls.append(field)
        else:raise AssertionError('unrejected native reader alteration '+field)
    for field,value in [('actual_frame_clear',False),('hot_requests',1),('unique_coordinates',13)]:
        bad=copy.deepcopy(envelope);bad[field]=value
        try:fixed(bad)
        except (AssertionError,KeyError,ValueError):controls.append(field)
        else:raise AssertionError('unrejected envelope alteration '+field)
    assert source_snapshot(R)==current
    output=dict(status='PASS_C07_FROZEN_ENVELOPE_CURRENT_NATIVE2_AND_SAME_SOURCE_REUSE_SCOPE_ONLY',source_sha256=current['sha256'],envelope_current=True,current_native_cases=2,native_pending_dependency_rows=70,native_families=family_table,same_source_C06_reused=True,same_source_C05_lifecycle22_reused=True,negative_controls=controls,dependency_table=ref(tp),reader=ref(__file__),refs=list(REFS.values()),C07_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    write(B/'independent-verification.json',output);print(output['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
