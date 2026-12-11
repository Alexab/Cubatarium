"""Independent actual peer/focus/session/entry/last-owner physical effects12."""
import copy,runpy
from pathlib import Path
ctx=runpy.run_path(str(Path(__file__).with_name('n14_m05_arithmetic_verify.py')))
gl_reader=runpy.run_path(str(Path(__file__).with_name('n14_m05_c04_physical_ingress_verify.py')))
R=ctx['R'];B=ctx['B'].with_name('n14-m05-c05-surviving-lifecycle-r2')
ref,read,verify,linked,outcome=(ctx[k] for k in ('ref','read','verify','linked','outcome'))
def owned(section):return section['dependency'] or section['stale_light'] or section['owner']['accepted_work_owned']
def gates(raw):
    assert raw['stage']=='operation_completed' and raw['status'].startswith('PASS') and 'exception' not in raw and 0<raw['physical_seconds']<=10
    b,a,c=(raw[k] for k in ('before','after','consumer'));kind=raw['case'];full=raw['profile']=='full'
    if kind=='last-owner':
        assert b['dependency']==b['stale_light']==1 and b['source_current'] and b['full_binding_borrowed']==full
        assert a['clock_expired'] and a['binding_expired'] and a['expired_queries_rejected'] and a['query_requests']==0
        assert all(c[k] for k in ('same_address','old_source_rejected','current','new_source_current'));return
    assert raw['transition_gate'] and raw['consumer_gate'] and 0<raw['recovery_rounds']<=8
    for k in ('target','peer'):assert b[k]['dependency'] and b[k]['stale_light'] and b[k]['drawable']
    for state in (b,a,c):
        assert state['epoch']==b['epoch'] and state['independent_data'] and state['independent_publication'] and state['independent_current']
    if full:
        proof=raw['independent_light_input'];assert proof['inputs_complete'] and proof['read_set']
        assert all(x['coord'] not in ([0,-3,0],[-1,-3,0]) for x in proof['read_set'])
    if kind in ('peer-remove','target-remove-independent'):
        removed='peer' if kind=='peer-remove' else 'target';survivor='target' if removed=='peer' else 'peer'
        assert not a[removed]['present'] and not a[removed]['dependency'] and not a[removed]['stale_light'] and owned(a[survivor])
        assert c[removed]['incarnation']!=b[removed]['incarnation'] and c[survivor]['incarnation']==b[survivor]['incarnation']
        if removed=='peer':assert c['peer_data']==0 and c['new_peer_data']==8 and c['target_data']==c['edited_data']==8
        else:assert c['target_data']==c['edited_data']==0 and c['new_target_data']==8 and c['peer_data']==8
    else:
        assert owned(a['target']) and owned(a['peer']) and a['target_data']==a['edited_data']==a['peer_data']==8
        if kind=='quiesce':assert a['quiesced']
        if kind=='entry':assert a['entry_active']
        for k in ('target','peer'):assert c[k]['incarnation']==b[k]['incarnation']
        assert c['target_data']==c['edited_data']==c['peer_data']==8
    assert not c['quiesced'] and not c['entry_active']
    for k,coord in (('target',[0,-3,0]),('peer',[-1,-3,0])):
        s=c[k];assert s['current'] and s['drawable'] and s['present'] and s['demand_epoch']==c['epoch'] and s['demand_incarnation']==s['incarnation']
        if full:
            assert s['binding_epoch']==c['epoch']
            stamp=next(x for x in s['binding_stamps'] if x['coord']==coord);assert stamp['incarnation']==s['incarnation']
    if full and kind=='peer-remove':assert next(x for x in c['target']['binding_stamps'] if x['coord']==[-1,-3,0])['incarnation']==c['peer']['incarnation']

def main():
    summary=read(B/'summary.json');reg=linked(summary['registration']);c=linked(reg['contract']);verify(reg['driver']);linked(reg['amendment'])
    assert ctx['source_snapshot'](R)==reg['source'];outcome(linked(summary['build']),1200)
    expected=[x['case']+'-'+x['profile'] for x in c['cases']];assert [x['id'] for x in summary['rows']]==expected and len(expected)==12
    qualified=[];raws=[]
    for row in summary['rows']:
        raw=linked(row['raw']);v=linked(row['outcome']);outcome(v,1200);verify(row['executable']);gates(raw)
        assert v['command']==[row['executable']['path'],'--boundary-repair-surviving-lifecycle',raw['case'],raw['profile'],row['raw']['path']]
        qualified.append(dict(id=row['id'],raw=row['raw'],outcome=row['outcome'],GL=gl_reader['logs'](v,raw)));raws.append(raw)
    controls=[]
    for mutation in ('lost-survivor-owner','foreign-demand','foreign-peer-stamp','independent-publish-changed','coupled-independent-light-input','unexpired-last-owner'):
        bad=copy.deepcopy(next(x for x in raws if x['case']=='last-owner' and x['profile']=='full') if mutation=='unexpired-last-owner' else next(x for x in raws if x['case']=='peer-remove' and x['profile']=='full'))
        try:
            if mutation=='lost-survivor-owner':
                s=bad['after']['target'];s['dependency']=s['stale_light']=s['owner']['accepted_work_owned']=False
            elif mutation=='foreign-demand':bad['consumer']['target']['demand_incarnation']+=1
            elif mutation=='foreign-peer-stamp':next(x for x in bad['consumer']['target']['binding_stamps'] if x['coord']==[-1,-3,0])['incarnation']+=1
            elif mutation=='independent-publish-changed':bad['after']['independent_publication']=False
            elif mutation=='coupled-independent-light-input':bad['independent_light_input']['read_set'].append(dict(coord=[0,-3,0],incarnation=1))
            else:bad['after']['clock_expired']=False
            gates(bad)
        except AssertionError:controls.append(dict(mutation=mutation,rejected=True))
        else:raise AssertionError('unrejected surviving lifecycle control '+mutation)
    assert ctx['source_snapshot'](R)==reg['source']
    result=dict(status='PASS_SCOPED_C05_SURVIVING_PEER_FOCUS_SESSION_ENTRY_LAST_OWNER12',registration=ref(B/'registration.json'),reader=ref(__file__),source_sha256=reg['source']['sha256'],summary=ref(B/'summary.json'),qualified=qualified,negative_controls=controls,refs=list(ctx['REFS'].values()),canonical_current_source_qualified=False,C05_complete=False,M05_complete=False,N14_complete=False,full_S0_S6_complete=False)
    p=B/'independent-verification.json';assert not p.exists();p.write_text(ctx['json'].dumps(result,indent=2)+'\n',encoding='utf-8');print(result['status'])
if __name__=='__main__':main()
