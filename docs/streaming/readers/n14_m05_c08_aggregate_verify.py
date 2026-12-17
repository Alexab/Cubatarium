"""Full original M05 C01-C08 evidence/source reconciliation; no engine launch."""
import copy,hashlib,json,subprocess,sys
from pathlib import Path
R=Path(__file__).resolve().parents[3];D=R/'docs/streaming';H=R/'build/desktop-msvc/s4-blockmerge-source';B=H/'n14-m05-c08-aggregate-r1';REFS={}
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
from engine_smoke_run import world_fingerprint
def ref(p):
    p=Path(p);b=p.read_bytes();v=dict(path=str(p.resolve()),sha256=hashlib.sha256(b).hexdigest(),bytes=len(b));REFS[v['path']]=v;return v
def read(p):ref(p);return json.loads(Path(p).read_text(encoding='utf-8-sig'))
def verify(v):assert ref(v['path'])==v,v['path'];return Path(v['path'])
def linked(v):return read(verify(v))
def checks(proofs,receipts):
    assert set(proofs)==set(receipts)=={'C%02d'%i for i in range(1,8)}
    for key in proofs:assert receipts[key][key+'_complete'] and proofs[key]['status'].startswith('PASS')
    p=proofs['C01'];assert [x['id'] for x in p['rows']]==['R%02d'%i for i in range(1,8)] and not p['mapping_is_production_bound']
    p=proofs['C02'];assert not p['remaining_gaps'] and len(p['components'])==13 and [x['id'] for x in p['rows']]==['R%02d'%i for i in range(1,8)] and all(x['verdict']=='PASS_NUMERIC_SOURCE' for x in p['rows'])
    p=proofs['C03'];assert p['actual_mutator_executed'] and p['production_ingress_source_bindings']==3 and p['pricing_samples']==18 and p['original_insertion_refusal_positions']==15 and p['heap_constructor_refusal_positions']==14
    assert [p[k] for k in ('record_payload_bytes','record_node_bytes','record_sentinel_bytes','fixed_record_source_bytes','coordinator_inline_bytes','constructor_requested_bytes','heap_constructor_requested_bytes')]==[240,304,304,344,696,984,1680]
    p=proofs['C04'];assert p['all_C04_gates_pass'] and (p['original937_positions'],p['current_affected_positions'],p['reused_unchanged_positions'],p['prior_changed_positions_current_join'],p['new_ingress_refusal_positions'])==(937,356,534,47,282)
    assert p['new_ingress_controls']==4 and len(p['dependency_queue_controls'])==6 and p['face_debt_consumer_control']
    p=proofs['C05'];assert p['all_C05_gates_pass'] and p['physical_cases']==22 and p['terminal_current']==2 and p['retry_C04_reused_by_exact_no_reset_dependency'] and p['coordinator_epoch_missing_target_and_unique_owner_rules_verified']
    assert [x['id'] for x in p['classes']]==['W%02d'%i for i in range(1,10)] and all(x['verdict']=='PASS' for x in p['classes'])
    p=proofs['C06'];assert p['C06_complete'] and p['operation_cases']==4 and p['phases']==3 and p['context_cases']==6 and p['lifecycle_cases']==9 and p['physical_cases']==1 and p['source_restored_exactly'] and len(p['negative_controls'])==12
    p=proofs['C07'];assert p['C07_pass_candidate'] and p['shared_current_cases']==55 and p['current_desktop_executions']==3 and p['logical_native_reuse_by_current_shared_evidence']==69 and p['native_pending_rows']==0 and len(p['negative_controls'])==10
def main():
    assert not (B/'verification.json').exists(),'fresh aggregate result only'
    cp=D/'S4_02_M05_C08_AGGREGATE_CONTRACT_2026_12_12.json';contract=read(cp);parent=read(D/contract['parent']);assert [x['id'] for x in parent['cases']]==['C%02d'%i for i in range(1,9)]
    current=source_snapshot(R);B.mkdir(exist_ok=True)
    registration=dict(contract=ref(cp),source=current,baseline_head=contract['baseline_head'])
    if (B/'registration.json').exists():assert read(B/'registration.json')==registration
    else:(B/'registration.json').write_text(json.dumps(registration,indent=2)+'\n',encoding='utf-8')
    approved={(x['original']['path'],x['original']['sha256'],x['original']['bytes']):x for x in contract['approved_historical_source_versions']};assert len(approved)==10
    historical={};receipts={};proofs={};witnesses={};raw_refs=0
    for spec in contract['component_receipts']:
        key=spec['id'];receipt=read(spec['receipt']);receipts[key]=receipt;proof=linked(spec['proof']);proofs[key]=proof
        assert spec['proof']==receipt.get('verification',receipt.get('source_map'))
        witness=receipt.get('required_committed_witness',receipt.get('committed_witness'));w=linked(witness) if isinstance(witness,dict) else read(witness);witnesses[key]=w
        assert w['status'].startswith('PASS') and w.get('source_sha256')==receipt['source_sha256']
        if key=='C01':assert w['source_map']==receipt['source_map']
        else:
            assert w['receipt']==ref(spec['receipt'])
            if key=='C06':
                assert w['status']=='PASS_COMMITTED_C06_WITNESS' and 'C06_complete' not in w and w['M05']=='6/8' and w['tracked_clean'] and w['all_references_verified']==107
                rel=Path(spec['receipt']).relative_to(R).as_posix();committed=json.loads(subprocess.check_output(['git','show',w['head']+':'+rel],cwd=R));assert committed==receipt and proof['C06_complete']
            else:assert w[key+'_complete']
        for value in proof.get('refs',proof.get('references',[])):
            raw_refs+=1
            if ref(value['path'])==value:continue
            identity=(value['path'],value['sha256'],value['bytes']);assert identity in approved,identity
            pin=approved[identity];assert key in pin['component_owners']
            if identity in historical:continue
            blob=subprocess.check_output(['git','show',pin['commit']+':'+pin['relative']],cwd=R)
            data=blob if pin['encoding']=='GIT_BLOB_LF' else blob.replace(b'\n',b'\r\n')
            assert len(data)==value['bytes'] and hashlib.sha256(data).hexdigest()==value['sha256']
            target=B/'historical-source'/value['sha256'][:12]/pin['relative'];target.parent.mkdir(parents=True,exist_ok=True)
            if target.exists():assert target.read_bytes()==data
            else:target.write_bytes(data)
            historical[identity]=dict(original=value,archive=ref(target),git_commit=pin['commit'],component_owners=pin['component_owners'],current=ref(value['path']))
    assert set(historical)==set(approved) and raw_refs==9549
    read(B/'reader-schema-correction.json');ref(B/'reader-original-witness-schema.py')
    checks(proofs,receipts)
    # Numeric helpers/policies remain exactly compiled C02. Later production
    # changes are solely the C03 shared mutator,C04 face fix,C05 reset queues.
    latest=linked(proofs['C02']['latest_frozen_verification']);s02=linked(latest['summary']);r02=linked(s02['registration'])
    delta={p for p in set(current['files'])|set(r02['source']['files']) if current['files'].get(p)!=r02['source']['files'].get(p)}
    prod={p for p in delta if not p.startswith('src/Test/')};assert prod=={'src/Render/Mesh/ChunkMeshCache.cpp','src/World/Streaming/ChunkEmergeCoordinator.cpp','src/World/Streaming/ChunkEmergeCoordinator.h'}
    def old(p):return subprocess.check_output(['git','show',r02['head']+':'+p],cwd=R).decode('utf-8').replace('\r\n','\n')
    cache='src/Render/Mesh/ChunkMeshCache.cpp';text=(R/cache).read_text(encoding='utf-8');patch='  // Coordinate-only repair notifications belong to the retired capture epoch.\n  PendingMeshDependencyInvalidations_.clear();\n  PendingStaleLightRemeshes_.clear();\n'
    assert text.count(patch)==1 and text.replace(patch,'')==old(cache)
    coordinator='src/World/Streaming/ChunkEmergeCoordinator.cpp';text=(R/coordinator).read_text(encoding='utf-8')
    face="              // d points from this target to its neighbor, so inspect the\n              // target's face in d rather than the neighbor's opposite face.\n              const int face = ChunkMeshFaceIndexForDelta(d);"
    assert text.count(face)==1 and text.count('TryCoalesceSeaSeamRemesh(peer)')==1 and text.count('TryCoalesceSeaSeamRemesh(n)')==2
    projected=text.replace(face,'              const int face = SeaSeamPeerFaceTowardPublisher(d.x, d.z);').replace('TryCoalesceSeaSeamRemesh(peer)','SeaSeamRemeshCoalesceCols.insert(peer).second').replace('TryCoalesceSeaSeamRemesh(n)','SeaSeamRemeshCoalesceCols.insert(n).second');assert projected==old(coordinator)
    header='src/World/Streaming/ChunkEmergeCoordinator.h';text=(R/header).read_text(encoding='utf-8');method='  bool TryCoalesceSeaSeamRemesh(glm::ivec3 coord)\n  {\n    return SeaSeamRemeshCoalesceCols.insert(coord).second;\n  }\n'
    assert text.count(method)==1 and text.replace(method,'')==old(header)
    for p in prod:ref(R/p)
    for key in ('C05','C06','C07'):assert proofs[key].get('source_sha256',proofs[key].get('source'))==current['sha256']
    # The complete test source changes are limited to isolated fixture/CLI
    # additions already reconciled by C05/C07 exact source projections.
    assert delta-prod=={'src/Test/BoundaryRepairEnvelopeFixture.h','src/Test/BoundaryRepairLifecycleFixture.h','src/Test/BoundaryRepairOwnerPricingFixture.h','src/Test/BoundaryRepairPhysicalIngressFixture.h','src/Test/BoundaryRepairSurvivingLifecycleFixture.h','src/Test/Native/CoordinatorCoverageWriterCases.h','src/Test/WorldOwnedStorageTest.cpp'}
    for p in delta-prod:ref(R/p)
    # Finite initial findings,closed by actual evidence rather than rewriting
    # the historical source-review ledger's OPEN dispositions.
    assert {x['id'] for x in proofs['C01']['unresolved_findings']}=={'F01','F02','F03'}
    findings=[dict(id='F01',verdict='PASS',closure=['C05 actual reset/replacement failures then retirement fix/lifecycle22','C07 current canonical dependencies']),dict(id='F02',verdict='PASS',closure=['C02 all7 numeric source families/no remaining gaps','C03 full XYZ keys/current source projection']),dict(id='F03',verdict='PASS',closure=['C03 complete actual owner pricing','C04 original937 andnew282 real refusal/successor','C05 lifecycle9','C06 omission/restoration','C07 current/shared native72'])]
    families=[]
    for row in proofs['C01']['rows']:
        numeric=next(x for x in proofs['C02']['rows'] if x['id']==row['id'])
        families.append(dict(id=row['id'],producer=row['producer_input'],queue_owner=row['owned_queue_or_state'],consumer=row['consumer'],numeric_gate=numeric['gate'],closures=['C02','C04','C05','C06','C07']+(['C03'] if row['id'] in ('R04','R05') else []),verdict='PASS_M05_SCOPE'))
    # Actual C07 has no pending native dependencies and explicit current-vs-
    # historical dispositions. It does not qualify whole S6 visual/performance.
    table=linked(proofs['C07']['disposition_table']);assert len(table['rows'])==len({x['id'] for x in table['rows']})==72 and table['pending_rows']==0
    assert not any(x['current_disposition'].startswith('PENDING') for x in table['rows'])
    canonical=H/'n14-m05-c07-o37-r1';reg=read(canonical/'registration.json');assert reg['source']==current
    validate_record(linked(reg['provenance']),current,verify(reg['executable']));validate_record(linked(reg['provenance']),current,R/'bin/Cubatarium.exe')
    config=read(D/'S4_02_M05_C07_FROZEN_RELEASE_CONTRACT_2026_12_12.json');assert ref(R/'bin/config.json')['sha256']==config['original_config_sha256'] and world_fingerprint(R/config['world'])==config['source_world_sha256'] and not (R/'bin/.engine-smoke.lock').exists()
    controls=[]
    def rejects(name,p,r):
        try:checks(p,r)
        except (AssertionError,KeyError):controls.append(name)
        else:raise AssertionError('unrejected aggregate control '+name)
    bad=copy.deepcopy(proofs);bad.pop('C06');rejects('missing-original-case',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C02']['remaining_gaps']=['unresolved'];rejects('numeric-gap',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C03']['record_node_bytes']=305;rejects('wrong-node-price',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C04']['original937_positions']=936;rejects('missing-original-refusal',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C05']['classes'].pop();rejects('missing-lifecycle-class',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C06']['source_restored_exactly']=False;rejects('missing-restoration',bad,receipts)
    bad=copy.deepcopy(proofs);bad['C07']['native_pending_rows']=1;rejects('native-pending',bad,receipts)
    bad=copy.deepcopy(receipts);bad['C07']['C07_complete']=False;rejects('unaccepted-component',proofs,bad)
    bad=ref(B/'registration.json');bad['sha256']='0'*64
    try:verify(bad)
    except AssertionError:controls.append('wrong-source-reference-hash')
    else:raise AssertionError('unrejected wrong hash')
    assert source_snapshot(R)==current
    cases=[dict(id=x['id'],gate=x['gate'],verdict='PASS',receipt=ref(contract['component_receipts'][i]['receipt'])) for i,x in enumerate(parent['cases'][:7])]
    cases.append(dict(id='C08',gate=parent['cases'][7]['gate'],verdict='PASS_PRECOMMIT_REQUIRES_RECEIPT_AUTHORITY_COMMIT_WITNESS',source_join='C02 exact3-production inverse plus current C05-C07 snapshot',initial_findings=findings))
    result=dict(status='PASS_ORIGINAL_M05_C01_C08_PREACCEPTANCE_REQUIRES_COMMITTED_WITNESS',contract=ref(cp),reader=ref(__file__),source_sha256=current['sha256'],cases=cases,source_families=families,initial_findings=findings,component_reference_checks=raw_refs,historical_source_reconstructions=list(historical.values()),current_production_delta_from_C02=sorted(prod),exact_production_inverse=True,native_logical_rows=72,current_desktop_executions=3,logical_native_reuse_by_current_shared_evidence=69,original_refusal_positions=937,new_ingress_refusal_positions=282,lifecycle_classes=9,lifecycle_physical_cases=22,record_payload_bytes=240,record_node_bytes=304,record_sentinel_bytes=304,fixed_record_source_bytes=344,coordinator_inline_bytes=696,coordinator_constructor_requested_bytes=984,coordinator_heap_and_constructor_requested_bytes=1680,negative_controls=controls,refs=list(REFS.values()),all_M05_gates_pass=True,C08_complete=False,M05_complete=False,N14_complete=False,A05_complete=False,whole_N_qualified=False,full_S0_S6_complete=False)
    (B/'verification.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'],len(REFS),'references',len(controls),'reader controls')
if __name__=='__main__':main()
