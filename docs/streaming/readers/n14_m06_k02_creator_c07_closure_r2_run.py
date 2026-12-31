"""Actual cooperative selected-result allocation refusal, before and after repair."""
import hashlib,json,shutil,subprocess,sys,time
from pathlib import Path
R=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(R/'tools'))
from engine_build_provenance import source_snapshot,validate_record
def write(p,v):p.write_text(json.dumps(v,indent=2)+'\n',encoding='utf-8')
def ref(p):
    p=Path(p);b=p.read_bytes();return dict(path=str(p),bytes=len(b),sha256=hashlib.sha256(b).hexdigest())
def main():
    stage='corrected'
    B=R/'build/desktop-msvc/s4-blockmerge-source'/('n14-m06-k02-creator-c06-baseline-r1' if stage=='original' else 'n14-m06-k02-creator-c07-closure-r2')
    B.mkdir(exist_ok=False);source=source_snapshot(R)
    write(B/'registration.json',dict(stage=stage,source=source,prior_source=json.loads((R/'build/desktop-msvc/release-provenance.json').read_text(encoding='utf-8-sig'))['source'],contract=ref(R/'docs/streaming/S4_02_M06_K02_CREATOR_C07_EXECUTION_CONTRACT_2026_12_12.json'),driver=ref(__file__),head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=R,text=True).strip()))
    for f in ['src/World/Physics/FallingBlockRules.cpp','src/World/Physics/FallingBlockRulesRegistry.cpp','src/World/Core/WorldCooperativeOps.cpp','src/World/Core/WorldCooperativeOps.h','src/Test/TerrainCreatorPhysicsClosureFixture.h','src/World/IO/AsyncChunkIO.h','src/World/IO/AsyncChunkIO.cpp','src/World/Chunks/ChunkBuffer.h','src/Test/TerrainCreatorIoControlFixture.h','src/World/Streaming/WorldStreaming.cpp','src/World/IO/TerrainSliceLoad.h','src/World/Chunks/ChunkManager.cpp','src/World/Chunks/ChunkManager.h','src/World/Chunks/ChunkBuffer.cpp','src/Test/TerrainCreatorIoContextFixture.h','src/World/Persistence/WorldPersistence.cpp','src/World/Chunks/ChunkLoadScheduler.cpp','src/World/Chunks/ChunkBuffer.h','src/World/Chunks/GenerationColumnSourcePublication.h','src/World/Streaming/WorldStreaming.cpp']:
        p=B/'preimages'/f;p.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(R/f,p)
    shutil.copy2(R/'src/World/Core/World.cpp',B/'World.cpp');shutil.copy2(R/'src/World/Core/World.h',B/'World.h')
    def run(command,label,limit=1200):
        assert source_snapshot(R)==source;p=B/label;p.mkdir();start=time.monotonic();timeout=False
        with (p/'stdout.log').open('wb') as stdout,(p/'stderr.log').open('wb') as stderr:
            child=subprocess.Popen(command,cwd=R,stdout=stdout,stderr=stderr);write(p/'running.json',dict(pid=child.pid,command=command))
            try:code=child.wait(timeout=limit)
            except subprocess.TimeoutExpired:
                timeout=True;subprocess.run(['taskkill','/PID',str(child.pid),'/T','/F'],stdout=stderr,stderr=stderr,timeout=15);code=child.wait(timeout=15)
        out=dict(command=command,pid=child.pid,exit_code=code,timeout=timeout,seconds=time.monotonic()-start,stdout=ref(p/'stdout.log'),stderr=ref(p/'stderr.log'));write(p/'outcome.json',out)
        assert source_snapshot(R)==source;assert code==0 and not timeout,(label,out);return p
    print('BUILD Windows Release '+stage,flush=True)
    run(['cmake','--build','build/desktop-msvc','--config','Release','--target','world_owned_storage_test','falling_blocks_stability_test','fluid_fill_policy_test','material_reaction_rules_test','--parallel','8'],'build')
    exe=B/'tested-world_owned_storage_test.exe';shutil.copy2(R/'build/desktop-msvc/Release/world_owned_storage_test.exe',exe)
    rows=[]
    for name in ['falling_blocks_stability_test','fluid_fill_policy_test','material_reaction_rules_test']:
        original=R/'build/desktop-msvc/Release'/(name+'.exe');archived=B/('tested-'+name+'.exe');shutil.copy2(original,archived)
        run([str(archived)],name)
    routes=[('closure','--terrain-creator-physics-closure'),('core-context','--terrain-creator-context'),('common-source','--terrain-creation-source')]
    for label,route in routes:
        p=run([str(exe),route,str(B/label/'raw.json')],label);v=json.loads((p/'raw.json').read_text(encoding='utf-8-sig'))
        rows.append(dict(id=label,raw=ref(p/'raw.json'),outcome=ref(p/'outcome.json')));write(B/'checkpoint.json',dict(rows=rows))
        print(label,v.get('status'),flush=True);assert 'exception' not in v
        if stage=='original':assert v['status']=='OBSERVED_COOPERATIVE_SELECTED_RESULT_LOSS'
        else:assert v['status'].startswith('PASS') or (label=='layout' and v['status']=='MEASURED_IO_DELIVERY_LAYOUT_ONLY')
    write(B/'summary.json',dict(status='OBSERVED_ORIGINAL_GAP' if stage=='original' else 'PASS_CREATOR_CONTEXT_REQUIRES_INDEPENDENT_JOIN',registration=ref(B/'registration.json'),executable=ref(exe),world_source=ref(B/'World.cpp'),rows=rows,K02_complete=False))
    if stage=='corrected':
        print('BUILD canonical desktop Release',flush=True)
        run([sys.executable,'-B','tools/release_build_with_provenance.py'],'canonical-build',2400)
        shutil.copy2(R/'build/desktop-msvc/release-provenance.json',B/'release-provenance.json');shutil.copy2(R/'bin/Cubatarium.exe',B/'tested-Cubatarium.exe')
        validate_record(json.loads((B/'release-provenance.json').read_text(encoding='utf-8-sig')),source,B/'tested-Cubatarium.exe')
        write(B/'canonical-summary.json',dict(provenance=ref(B/'release-provenance.json'),executable=ref(B/'tested-Cubatarium.exe'),outcome=ref(B/'canonical-build/outcome.json')))
if __name__=='__main__':main()
