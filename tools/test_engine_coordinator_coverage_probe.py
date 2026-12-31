"""Synthetic coverage report mutation tests; no native execution evidence."""
import copy
import unittest
from engine_coordinator_probe import COVERAGE_CASES, expected_profile, evaluate_coverage_report


def fixture(i):
    delta = {41:[1,0,0],42:[-1,0,0],43:[0,0,1],44:[0,0,-1],49:[0,1,0],50:[0,-1,0]}.get(i,[1,0,0])
    face = {(1,0,0):0,(-1,0,0):1,(0,0,1):4,(0,0,-1):5,(0,1,0):2,(0,-1,0):3}[tuple(delta)]
    before = dict(publisher_coverage=0 if i in (45,46) else 1,publisher_publication=1,publisher_incarnation=2,
                  target_wait=1 if i==46 else 0,target_publication=1,target_frames=5,
                  target_peer_mask=(1<<face) if i in (45,46,49,50) else 0,dependencies=0,
                  other_y_mask=63 if i==40 else 0,data_preserved=True,accepted_record_preserved=True,
                  publisher_drawable=False,publisher_current=False,target_current=False,
                  target_dirty=False,target_coalesced=False)
    after = dict(before,publisher_publication=2,publisher_drawable=True,publisher_current=True)
    if i in (41,42,43,44,47,48):
        after.update(target_frames=6,target_coalesced=True,target_dirty=True)
    if i in (49,50):after.update(dependencies=1,target_peer_mask=0)
    first = copy.deepcopy(after)
    if i==48:after['target_frames']=7
    consumer = dict(after,complete=True,target_current=True,target_publication=2,actual_current_successor=True,
                    independent_other_y_preserved=True,publisher_current=True)
    if i in (45,46):consumer.update(expected_unresolved_gate=True,actual_recovery_complete=False)
    return dict(schema='b05-original-coverage-native.v1',status='PASS_SCOPED_ORIGINAL_COVERAGE_NATIVE_FULL_B05_OPEN',
                selected_case=i,profile='flat',B05_complete=False,physical_seconds=0.1,
                application=dict(requested_profile='flat',active_pipeline='flat'),
                gl=dict(probed=True,force_cpu=True,query_error=0,version='synthetic',renderer='synthetic',glsl='synthetic'),
                regime=0 if i==38 else 1 if i==39 else 2,face_toward_publisher=face,delta=delta,
                publisher=[-v for v in delta],publisher_column_mask=63 if i==40 else 0,
                hot_birth_preserved=True,frame_between=i==48,prior_publisher_incarnation=1,
                before=before,first=first,after=after,consumer=consumer)


class CoverageReportControls(unittest.TestCase):
    def evaluate(self, r, i):return evaluate_coverage_report(r,f'coordinator-O{i+1}','flat')['status']

    def test_all_exact_selectors_and_effects(self):
        self.assertEqual(len(COVERAGE_CASES),13)
        for i in range(38,51):
            with self.subTest(i=i):
                self.assertEqual(expected_profile(f'coordinator-O{i+1}'),'flat')
                self.assertEqual(self.evaluate(fixture(i),i),'INCOMPLETE' if i in (45,46) else 'PASS')

    def test_current_provider_missing_operands_never_pass(self):
        for i in range(38,51):
            for key in ('gl','regime','face_toward_publisher','publisher_column_mask','hot_birth_preserved'):
                value=fixture(i);del value[key]
                self.assertEqual(self.evaluate(value,i),'INCOMPLETE')

    def test_actual_normal_recovery_shape_required(self):
        for i in (45,46):
            value=fixture(i);current=dict(value['after'],target_current=True,target_publication=2,target_peer_mask=0,target_wait=0,publisher_coverage=1)
            data=dict(target_voxel=8,corner_voxel=8,corner_record_same=True,corner_voxels_ready=True,
                      corner_current=True,corner_inputs_current=True,corner_publication=2,corner_expected_publication=1)
            value['normal_recovery']=dict(complete=True,accepted_data_after_maintenance=True,rounds=1,
                stages=[dict(data_after=data)],after=current,after_owner=dict(incarnation=2,world_epoch=1),
                before_owner=dict(incarnation=2,world_epoch=1))
            self.assertEqual(self.evaluate(value,i),'PASS')
            for path,key,bad in [(('normal_recovery',),'complete',False),(('normal_recovery',),'rounds',33),
                                 (('normal_recovery','after'),'target_wait',1),
                                 (('normal_recovery','after_owner'),'incarnation',3),
                                 (('normal_recovery','after_owner'),'world_epoch',2),
                                 (('normal_recovery','after'),'target_publication',1)]:
                changed=copy.deepcopy(value);obj=changed
                for p in path:obj=obj[p]
                obj[key]=bad
                self.assertEqual(self.evaluate(changed,i),'FAIL')
            value['normal_recovery']['stages'][0]['data_after']['corner_voxel']=0
            self.assertEqual(self.evaluate(value,i),'FAIL')

    def test_common_mutations(self):
        edits=[((), 'schema','unit-report'),((),'status','PASS'),((),'selected_case',True),
               ((),'B05_complete',True),((),'physical_seconds',float('inf')),((),'physical_seconds',10.01),
               ((),'hot_birth_preserved',1),((),'regime',True),((),'delta',[True,0,0]),
               (('gl',),'query_error',True),(('gl',),'force_cpu',False),(('gl',),'renderer',''),
               (('after',),'data_preserved',False),(('after',),'accepted_record_preserved',False),
               (('after',),'publisher_current',False),(('after',),'publisher_publication',1),
               (('after',),'publisher_incarnation',3),(('after',),'target_publication',2),
               (('after',),'target_frames',True),(('consumer',),'complete',1)]
        for i in range(38,51):
            for path,key,bad in edits:
                with self.subTest(i=i,path=path,key=key):
                    value=fixture(i);obj=value
                    for p in path:obj=obj[p]
                    obj[key]=bad
                    self.assertEqual(self.evaluate(value,i),'FAIL')

    def test_family_specific_mutations(self):
        for i,path,key,bad in [(38,(),'publisher_column_mask',1),(39,('after',),'publisher_coverage',0),
                              (40,('consumer',),'other_y_mask',0),(41,('after',),'target_coalesced',False),
                              (45,('after',),'publisher_coverage',1),(46,(),'prior_publisher_incarnation',2),
                              (47,('after',),'target_frames',7),(48,(),'frame_between',False),
                              (49,('after',),'dependencies',0),(50,('after',),'target_peer_mask',8)]:
            value=fixture(i);obj=value
            for p in path:obj=obj[p]
            obj[key]=bad
            self.assertEqual(self.evaluate(value,i),'FAIL')
        for bad in (None,[],{},'PASS'):
            self.assertEqual(self.evaluate(bad,38),'FAIL')

if __name__=='__main__':unittest.main()
