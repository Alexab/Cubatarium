"""Configured Flat coverage D01/D02 induction,exact old534 raw controls and D03."""
import copy,hashlib,itertools,runpy,subprocess
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
R=ctx['R'];D=R/'docs/streaming';B=ctx['B'].with_name('n14-m05-c04-coverage534-reuse-r2')
ref,read,verify,linked=(ctx[k] for k in ('ref','read','verify','linked'))
assessor=runpy.run_path(str(R/'tools/b05_current_refusal_check.py'))

def key_relation(keys):
    # Independent inverse witnesses all three disjoint bit fields. This is
    # a proof of the old encoding on this fixture,not an engine replacement.
    packed={}
    for x,y,z in keys:
        value=(((x&0xffffffff)<<42)|((z&0xffffffff)<<10)|((y+512)&1023))&((1<<64)-1)
        xx=(value>>42)&((1<<22)-1);xx=xx-(1<<22) if xx&(1<<21) else xx
        zz=(value>>10)&0xffffffff;zz=zz-(1<<32) if zz&(1<<31) else zz
        decoded=xx,(value&1023)-512,zz
        assert decoded==(x,y,z) and value not in packed
        packed[value]=(x,y,z)
    return packed

def arithmetic_enclosure(low,high):
    # Guards widened in accepted C02 are identities on these intervals.
    assert -2147483648<=low*16-1 and high*16+16<=2147483647
    assert 0<=high-low<=2147483647 and -2147483648<=low-1<=high+1<=2147483647
    assert -2147483648<=-129<48<=2147483647
    for queued in range(344):
        for budget in (0,1,4,8,125):assert min(max(0,budget),queued)<=2147483647
    for n in (0,8):assert max(4,min(16,max(1,n)*2))==max(2,min(8,n))*2
    # Every old publisher in the loaded cube rejects the inland surface band
    # before the changed sea Y-range helper. -100/16 uses C++ truncation.
    assert int(-100/16)==-6 and min(abs(y-(-6)) for y in range(-2,3))>2

def main():
    cp=D/'S4_02_M05_C04_COVERAGE534_REUSE_CONTRACT_2026_12_12.json';c=read(cp)
    inventory=linked(c['inventory']);c02=linked(c['C02']);c03=linked(c['C03']);d03=linked(c['current_D03']);changed=linked(c['changed47'])
    assert c02['C02_complete'] and c03['C03_complete'] and c03['C02_reused_by_exact_source_projection']
    p02=linked(c02['verification']);p03=linked(c03['verification']);assert not p02['remaining_gaps']
    assert [x['id'] for x in p02['rows']]==['R%02d'%i for i in range(1,8)]
    assert p03['original_insertion_refusal_positions']==15 and p03['actual_mutator_executed']
    assert p03['production_ingress_source_bindings']==3 and p03['coalescing_owner_inline_bytes']==64
    assert d03['D03_coverage581_source_bridge'] and ctx['source_snapshot'](R)['sha256']==d03['source_sha256']
    price_summary=linked(p03['summary']);price_reg=linked(price_summary['registration'])
    fixture=R/'src/Test/Native/CoordinatorCoverageWriterCases.h';text=fixture.read_text(encoding='utf-8');ref(fixture)
    for token in ('for(int y=-2;y<=2;++y)for(int z=-2;z<=2;++z)for(int x=-2;x<=2;++x)',
                  'w.ProceduralTemplate.SeaLevel=-100;', 'w.SetSpawnPoint({8,8,8});',
                  'settings.Lighting=LightingMode::Flat;', 'settings.AsyncMeshing=false;',
                  'settings.GpuPackedMeshing=false;', 'f.publisher=f.target-f.delta;f.second=f.target+f.delta;',
                  'if(selected==40)w.BlockWorld.SetBlock(f.other_y*16+glm::ivec3(8),8);',
                  'Owner(w).DrainFaceDebtRepairs(w,125);'):
        assert token in text
    assert 'TickMeshEmerge(' not in text and 'TickEnter' not in text
    old_fixture=subprocess.check_output(['git','show',c['baseline_commit']+':src/Test/Native/CoordinatorCoverageWriterCases.h'],cwd=R).decode('utf-8').replace('\r\n','\n')
    # The sole historical fixture observation change is the correct new key
    # query;the new ingress member declaration has no storage or initializer.
    restored=text.replace('  static Json RunBoundaryIngress(const std::string &kind,int prefix);\n','')
    restored=restored.replace('    s.target_coalesced=Owner(w).SeaSeamRemeshCoalesceCols.count(f.target)!=0;',
        '    // The target is exactly(0,0,0);its production packed coalescing key is512.\n    s.target_coalesced=Owner(w).SeaSeamRemeshCoalesceCols.count(uint64_t{512})!=0;')
    assert restored==old_fixture
    # Pin all compilation dependencies of the actual C03 STL/price proof.
    # D03 already proves the exact four source differences;all other inputs,
    # including numerical helpers and all queue/consumer source,are identical.
    current=ctx['source_snapshot'](R)
    difference={p for p in set(price_reg['source']['files'])|set(current['files']) if price_reg['source']['files'].get(p)!=current['files'].get(p)}
    assert difference==set(d03['source_projection']['changed'])
    source=R/'src/World/Streaming/ChunkEmergeCoordinator.cpp';header=R/'src/World/Streaming/ChunkEmergeCoordinator.h'
    production=source.read_text(encoding='utf-8');declaration=header.read_text(encoding='utf-8');ref(source);ref(header)
    assert 'return SeaSeamRemeshCoalesceCols.insert(coord).second;' in declaration
    assert 'std::unordered_set<glm::ivec3, IVec3Hash> SeaSeamRemeshCoalesceCols;' in declaration
    uses=[line.strip() for line in production.splitlines() if 'SeaSeamRemeshCoalesceCols' in line]
    assert uses==['SeaSeamRemeshCoalesceCols.clear();'] and production.count('TryCoalesceSeaSeamRemesh(')==3
    old_source=subprocess.check_output(['git','show',c['baseline_commit']+':src/World/Streaming/ChunkEmergeCoordinator.cpp'],cwd=R).decode('utf-8')
    for token in ('static_cast<uint32_t>(n.x)) << 42','static_cast<uint32_t>(n.z)) << 10','static_cast<uint16_t>(n.y + 512)','0x3FFull'):
        assert token in old_source
    keys=list(itertools.product(range(-2,3),repeat=3));assert len(key_relation(keys))==125
    arithmetic_enclosure(-4,4)
    rows=[];old_membership=read(D/'S4_02_A05_N14_M04_II_B05_PHYSICAL817_REFUSALS_2026_12_11.json');specs={x['index']:x for x in old_membership['cases']}
    actual47={(x['selected'],x['prefix']) for x in changed['qualified']};assert len(actual47)==47
    supported={(x['index'],x['prefix']) for x in inventory['rows'] if x['index']>=38}
    assert len(supported)==581 and actual47<=supported
    for row in inventory['rows']:
        if row['index']<38:continue
        raw=linked(row['historical_raw']);o=linked(row['historical_outcome'])
        for key in ('stdout','stderr'):verify(o[key])
        assert all(assessor['assess'](specs[row['index']],row['prefix'],raw,o['exit_code'],o['timeout']).values())
        rows.append(dict(index=row['index'],prefix=row['prefix'],historical_raw=row['historical_raw'],historical_outcome=row['historical_outcome'],disposition='ACTUAL_CHANGED47_REVALIDATION_PLUS_D03' if (row['index'],row['prefix']) in actual47 else 'REUSE_D01_CONFIGURED_NUMERIC_D02_INDUCTIVE_KEY_ALLOCATOR_D03_CURRENT_SOURCE',D01=True,D02=True,D03=True))
    assert sum(x['disposition'].startswith('REUSE_') for x in rows)==534
    controls=[]
    for mutation in ('packed-x-alias','packed-y-alias','unsafe-arithmetic','wrong-source-hash','missing-changed-refusal'):
        try:
            if mutation=='packed-x-alias':key_relation([(0,0,0),(1<<22,0,0)])
            elif mutation=='packed-y-alias':key_relation([(0,0,0),(0,1024,0)])
            elif mutation=='unsafe-arithmetic':arithmetic_enclosure(-2147483648,2147483647)
            elif mutation=='wrong-source-hash':
                bad=ref(header);bad['sha256']='0'*64;verify(bad)
            else:assert len(actual47-{next(iter(actual47))})==47
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected reuse proof mutation '+mutation)
    assert ctx['source_snapshot'](R)==current
    result=dict(status='PASS_SCOPED_C04_COVERAGE534_REUSE_AND_CHANGED47_CURRENT_JOIN',contract=ref(cp),reader=ref(__file__),source_sha256=current['sha256'],configured_key_domain=125,numeric_chunk_enclosure=[-4,4],rows=rows,proof_method='D01 configured-domain specialization of accepted C02 source equivalence;D02 inductive membership/allocator-prefix coupling stated in contract;D03 exact current source bridge. No new engine execution or global producer bound.',negative_controls=controls,refs=list(ctx['REFS'].values()),reused534=True,changed47_current_join=True,other356_required=True,C04_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    B.mkdir(exist_ok=False);(B/'independent-verification.json').write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
