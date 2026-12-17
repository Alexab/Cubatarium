"""Check shared input-only write arithmetic; no queue lifetime claim."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"tools"))
from engine_build_provenance import source_snapshot,validate_record

def read(path):return json.loads(path.read_text(encoding="utf-8-sig"))
def end(source,start):
    opening=source.index("{",start);depth=1;cursor=opening+1
    while depth:
        if source[cursor]=="{":depth+=1
        elif source[cursor]=="}":depth-=1
        cursor+=1
    return cursor
def body(source,start):return source[source.index("{\n",start)+2:end(source,start)-1].strip()

def main():
    base=ROOT/"build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-write-input-r1"
    contract_path=ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_QUEUED_WRITE_INPUT_CONTRACT_2026_12_12.json"
    contract=read(contract_path);registration=read(base/"registration.json");source=source_snapshot(ROOT)
    assert source==registration["source"]
    execution=read(base/"execution.json");assert execution["status"]=="PASS_FROZEN_RELEASE_BORROWED_WRITE_INPUT" and execution["source_sha256"]==source["sha256"] and execution["source_frozen"]
    refs=[];old={}
    def reference(path):
        data=path.read_bytes();refs.append({"path":str(path),"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()})
    for ref in contract["preimages"]:
        path=Path(ref["path"]);data=path.read_bytes();assert len(data)==ref["bytes"] and hashlib.sha256(data).hexdigest()==ref["sha256"]
        name=path.as_posix().split("/preimages/",1)[1];old[name]=path.read_text(encoding="utf-8-sig");reference(path);reference(ROOT/name)
    name="src/WorldGen/Features/ObjectFeaturePlacer.cpp";current=(ROOT/name).read_text(encoding="utf-8-sig");projected=current
    for cls in ["UObjectPrefabPlacementStrategy","UProceduralShrubPlacementStrategy","UProceduralTreePlacementStrategy","UScatterBlocksPlacementStrategy"]:
        a=old[name].index("class "+cls);start=old[name].index("  std::optional<WorldGenWriteExtent>\n  WriteExtent(",a);finish=end(old[name],start);original=old[name][start:finish]
        a=current.index("class "+cls);start=current.index("  static std::optional<WorldGenWriteExtent> ReadInputExtent(",a)
        expected=body(original,0).replace("ctx.Settings","settings").replace("GetPrefabWriteExtent(ctx,","GetPrefabWriteExtent(objects,")
        assert body(current,start)==expected
        a=projected.index("class "+cls);start=projected.index("  static std::optional<WorldGenWriteExtent> ReadInputExtent(",a);last=projected.index("  InputWriteExtent(",start)
        projected=projected[:start]+original+projected[end(projected,last):]
    old_start=old[name].index("WorldGenWriteExtent GetPrefabWriteExtent(const WorldGenContext &ctx,");original=old[name][old_start:end(old[name],old_start)]
    start=projected.index("WorldGenWriteExtent GetPrefabWriteExtent(const UObjectLibrary *objects,");last=projected.index("WorldGenWriteExtent GetPrefabWriteExtent(const WorldGenWriteInputView &input,",start)
    assert body(projected,start)==body(original,0).replace("ctx.Objects ? ctx.Objects->GetShared(name)","objects ? objects->GetShared(name)")
    projected=projected[:start]+original+projected[end(projected,last):]
    old_start=old[name].index("std::optional<WorldGenWriteExtent>\nGetObjectFeatureWriteExtent(");original=old[name][old_start:end(old[name],old_start)]
    start=projected.index("static std::optional<WorldGenWriteExtent> ReadStrategyWriteExtent(");template=projected.index("template<class Input> static std::optional<WorldGenWriteExtent>",start)
    expected=body(original,0).replace("const auto &config = GetObjectFeatures(ctx);\n  ","").replace("strategy->WriteExtent(ctx, rule)","ReadStrategyWriteExtent(*strategy,ctx,rule)")
    assert body(projected,template)==expected
    assert "{return strategy.WriteExtent(ctx,rule);}" in projected and "{return strategy.InputWriteExtent(input,rule);}" in projected
    assert "{return ReadFeatureWriteExtent(input,input.Features,pool);}" in projected
    last=projected.index("std::optional<WorldGenWriteExtent> GetObjectFeatureWriteExtent(const WorldGenWriteInputView &input,",start)
    projected=projected[:start]+original+projected[end(projected,last):]
    old_start=old[name].index("bool CaveFeaturesWriteWithinTerrainColumn(const WorldGenContext &ctx)");original=old[name][old_start:end(old[name],old_start)]
    start=projected.index("static bool CaveRulesWriteWithinTerrainColumn(");last=projected.index("bool CaveFeaturesWriteWithinTerrainColumn(const WorldGenWriteInputView &input)",start)
    assert body(projected,start)==body(original,0).replace("GetObjectFeatures(ctx).CaveFeatures","features.CaveFeatures")
    projected=projected[:start]+original+projected[end(projected,last):]
    assert projected==old[name]
    name="src/WorldGen/Pipelines/WorldGenStageRunner.cpp";current=(ROOT/name).read_text(encoding="utf-8-sig")
    old_start=old[name].index("std::optional<WorldGenWriteExtents>\nGetWorldGenWriteExtents(");original=old[name][old_start:end(old[name],old_start)]
    start=current.index("template<class Input> static std::optional<WorldGenWriteExtents>")
    expected=body(original,0).replace("generator.GetConfig().TerrainMode","config.TerrainMode").replace("  const auto &ctx = generator.GetContext();\n","").replace("  const auto &mask = generator.GetStageMask();\n","")
    assert body(current,start)==expected
    last=current.index("std::optional<WorldGenWriteExtents> GetWorldGenWriteExtents(const WorldGenWriteInputView &input,",start)
    assert current[:start]+original+current[end(current,last):]==old[name]
    report=read(base/"input.json");assert report["status"]=="PASS_BORROWED_WRITE_INPUT_ONLY_QUEUE_PUBLICATION_OPEN"
    assert report["comparisons"]==24 and report["queries"]==192 and report["query_allocations"]==0 and len(report["cases"])==24
    assert all(c["matching_extent"] and c["query_allocations"]==0 for c in report["cases"])
    controls=report["controls"];assert all(value for key,value in controls.items() if key!="library_version_binding_complete") and not controls["library_version_binding_complete"]
    assert report["layout"]=={"borrowed_view_bytes":40,"strategy_interface_bytes":8,"descriptor_bytes":56,"config_bytes":24}
    assert not report["queued_plan_complete"] and not report["C08_complete"]
    routes=["input","config","generation","coop-direct","coop-worker","worker"]
    for name in routes:
        assert read(base/(name+".json"))["status"]!="FAIL";reference(base/(name+".json"))
    for name in routes+["desktop"]:
        assert read(base/(name+".outcome.json"))["exit_code"]==0
        for suffix in [".outcome.json",".stdout",".stderr"]:reference(base/(name+suffix))
    validate_record(read(base/"release-provenance.json"),source,base/"tested-Cubatarium.exe")
    assert hashlib.sha256((base/"tested-world_owned_storage_test.exe").read_bytes()).hexdigest()==execution["unit_exe_sha256"]
    for path in [ROOT/"src/WorldGen/Core/WorldGenWriteInputView.h",ROOT/"src/Test/TerrainQueuedWriteInputFixture.h",contract_path,base/"registration.json",base/"execution.json",base/"execute.py",base/"release-provenance.json",base/"tested-world_owned_storage_test.exe",base/"tested-Cubatarium.exe",Path(__file__)]:reference(path)
    result={"status":"PASS_C08_BORROWED_WRITE_INPUT_PREREQUISITE_ONLY","source_sha256":source["sha256"],"old_builtin_and_stage_arithmetic_exact_projections":True,"placement_and_other_stage_code_exact_projection":True,"actual_pipeline_comparisons":24,"passive_queries":192,"passive_query_allocations":0,"borrowed_value_extent_bytes":40,"strategy_object_bytes_unchanged":8,"refs":refs,"queued_plan_complete":False,"T02_complete":False,"C08_complete":False,"K02_complete":False,"full_S0_S6_complete":False,"next":"Publish the measured input extent on actual queued request/physical lease with content/library/strategy identity and currentness;retain older outputs;then finish terrain and five-source union."}
    with (base/"verification.json").open("x",encoding="utf-8",newline="\n") as output:json.dump(result,output,indent=2);output.write("\n")
    print(json.dumps({"status":result["status"],"refs":len(refs)}))

if __name__=="__main__":main()
