"""Verify the actual manager prewrite core, not unimplemented input bindings."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"tools"))
from engine_build_provenance import source_snapshot,validate_record


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    base=ROOT/"build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-t02b-r1"
    contract_path=ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_T02B_PREWRITE_BOUND_CONTRACT_2026_12_12.json"
    contract=read(contract_path);registration=read(base/"registration.json")
    source=source_snapshot(ROOT);assert source==registration["source"]
    execution=read(base/"execution.json")
    assert execution["status"]=="PASS_FROZEN_RELEASE_PREWRITE_BOUND_CORE"
    assert execution["source_sha256"]==source["sha256"] and execution["source_frozen"]
    refs=[]
    def reference(path):
        data=path.read_bytes();refs.append({"path":str(path),"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()})
    old={}
    for ref in contract["preimages"]:
        path=Path(ref["path"]);data=path.read_bytes()
        assert len(data)==ref["bytes"] and hashlib.sha256(data).hexdigest()==ref["sha256"]
        old[path.as_posix().split("/preimages/",1)[1]]=path.read_text(encoding="utf-8-sig");reference(path)
    name="src/World/Chunks/TerrainCreationSource.h";current=(ROOT/name).read_text(encoding="utf-8-sig")
    start="struct TerrainCreationSource\n"
    legacy_before=old[name][old[name].index(start):old[name].index("\nclass TerrainCreationState\n",old[name].index(start))]
    legacy_after=current[current.index(start):current.index("\n// Borrowed prewrite interval certificate.",current.index(start))]
    assert legacy_before==legacy_after
    name="src/World/Chunks/ChunkManager.cpp";current=(ROOT/name).read_text(encoding="utf-8-sig")
    assert current.replace(",GetResidentTerrainColumnCount());",");")==old[name]
    # These four pre-existing fixtures change only their fixed-size expectation
    # and its explanatory label; preserve every original behavior assertion.
    for name in ["TerrainCreatorContextFixture.h","TerrainCreatorGenerationContextFixture.h","TerrainCreatorIoContextFixture.h","TerrainCreatorIoAsyncFixture.h"]:
        relative="src/Test/"+name
        before=old[relative].splitlines();after=(ROOT/relative).read_text(encoding="utf-8-sig").splitlines()
        assert len(before)==len(after)
        edits=[(a,b) for a,b in zip(before,after) if a!=b]
        assert len(edits)==1 and "==1056" in edits[0][0] and "==1064" in edits[0][1]
        assert "==19744" in edits[0][0] and "==19752" in edits[0][1]
    numeric=read(base/"numeric.json")
    assert numeric["status"]=="PASS_PREWRITE_NUMERIC_CORE_REAL_PRODUCER_BINDINGS_OPEN"
    cases={case["id"]:case for case in numeric["cases"]}
    assert set(cases)=={f"B{i:02}" for i in range(1,9)} and all(case["passed"] for case in cases.values())
    assert cases["B01"]["detail"]["preallocation_witnesses"]==2 and cases["B01"]["detail"]["passive_queries"]==16 and cases["B01"]["detail"]["query_allocations"]==0
    assert cases["B02"]["detail"]["actual_refusals"]==8 and cases["B02"]["detail"]["recovery_allocations"]==0 and cases["B02"]["detail"]["legacy_attempt_increment"]==9 and cases["B02"]["detail"]["numeric_bound_each_attempt"]==3
    assert cases["B03"]["detail"]=={"predecessor":3,"parent_input":2,"child_input":3,"numeric_union":8,"actual_columns":8}
    assert cases["B04"]["detail"]["unknown_sticky_until_actual_clear"] and cases["B04"]["detail"]["unscoped_data_preserved"]
    assert cases["B05"]["detail"]["rejected_before_allocation"] and cases["B05"]["detail"]["valid_data_installed"]==8 and not cases["B05"]["detail"]["new_admission_quota"]
    assert cases["B06"]["detail"]["revision_epoch_depth_exhaustion_rejected"]
    assert all(cases["B07"]["detail"].values())
    layout=numeric["layout"]
    assert {key:layout[key] for key in ["state_bytes","source_bytes","manager_bytes","block_world_bytes","world_bytes","streamer_bytes","record_payload_bytes"]}=={"state_bytes":48,"source_bytes":72,"manager_bytes":1064,"block_world_bytes":1616,"world_bytes":19752,"streamer_bytes":1632,"record_payload_bytes":240}
    assert numeric["scope_bytes"]==24 and numeric["admitted_source_bytes"]==80
    assert not cases["B08"]["detail"]["production_producer_bindings_complete"] and not numeric["C08_complete"] and not numeric["T02_complete"]
    routes=["numeric","public","generation","sync-io","async-io","physics"]
    for name in routes:
        assert read(base/(name+".json"))["status"]!="FAIL"
        reference(base/(name+".json"))
    for name in routes+["desktop"]:
        assert read(base/(name+".outcome.json"))["exit_code"]==0
        for suffix in [".outcome.json",".stdout",".stderr"]:reference(base/(name+suffix))
    validate_record(read(base/"release-provenance.json"),source,base/"tested-Cubatarium.exe")
    assert hashlib.sha256((base/"tested-world_owned_storage_test.exe").read_bytes()).hexdigest()==execution["unit_exe_sha256"]
    for name in old:reference(ROOT/name)
    for path in [ROOT/"src/Test/TerrainAdmittedBoundFixture.h",ROOT/"src/World/Core/WorldOwnedStorage.cpp",contract_path,base/"registration.json",base/"execution.json",base/"execute.py",base/"release-provenance.json",base/"tested-world_owned_storage_test.exe",base/"tested-Cubatarium.exe",Path(__file__)]:reference(path)
    result={"status":"PASS_C08_T02B_PREWRITE_NUMERIC_CORE_ONLY","source_sha256":source["sha256"],"cases_complete":[f"B{i:02}" for i in range(1,9)],"legacy_source_exact_projection":True,"factory_data_path_exact_projection":True,"old_fixture_behavior_assertions_preserved":True,"layout":layout,"fixed_added_bytes_per_manager":8,"fixed_added_bytes_per_world_including_embedded_manager":8,"new_heap_owners":0,"new_queues":0,"new_quotas":0,"refs":refs,"T02_complete":False,"C08_complete":False,"K02_complete":False,"M06_complete":False,"full_S0_S6_complete":False,"remaining":"Actual twelve producer input bindings,queued/unscheduled plans,terrain numeric union and same-world/frame/clock/context five-source join remain mandatory."}
    with (base/"verification.json").open("x",encoding="utf-8",newline="\n") as output:json.dump(result,output,ensure_ascii=False,indent=2);output.write("\n")
    print(json.dumps({"status":result["status"],"refs":len(refs),"T02_complete":False}))


if __name__=="__main__":main()
