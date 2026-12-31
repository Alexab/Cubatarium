"""Verify shared factory configuration only; not a queued write-domain proof."""
import hashlib
import json
from pathlib import Path
import re
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"tools"))
from engine_build_provenance import source_snapshot,validate_record


def read(path):return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    base=ROOT/"build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-config-r2"
    contract_path=ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_QUEUED_CONFIG_CONTRACT_2026_12_12.json"
    contract=read(contract_path);registration=read(base/"registration.json");source=source_snapshot(ROOT)
    assert source==registration["source"]
    execution=read(base/"execution.json");assert execution["status"]=="PASS_FROZEN_RELEASE_SHARED_FACTORY_CONFIG"
    assert execution["source_frozen"] and execution["source_sha256"]==source["sha256"]
    refs=[];old={}
    def reference(path):
        data=path.read_bytes();refs.append({"path":str(path),"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()})
    for ref in contract["preimages"]:
        path=Path(ref["path"]);data=path.read_bytes()
        assert len(data)==ref["bytes"] and hashlib.sha256(data).hexdigest()==ref["sha256"]
        name=path.as_posix().split("/preimages/",1)[1];old[name]=path.read_text(encoding="utf-8-sig");reference(path);reference(ROOT/name)
    name="src/WorldGen/Core/WorldGeneratorRegistry.cpp";current=(ROOT/name).read_text(encoding="utf-8-sig");projected=current
    names=["Flat","Heightmap","Hills","Mountains","Overworld","BetaRetro"]
    for generator in reversed(names):
        factory="std::unique_ptr<IUWorldGenPipeline> Create"+generator+"(WorldGenContext ctx)"
        a=old[name].index(factory);z=old[name].index("\n}",a)+2;original=old[name][a:z]
        body=original[original.index("{\n")+2:-2].replace("ctx.Settings","settings").replace("return MakeComposable(std::move(ctx), config);","return config;")
        start=current.index("ComposableWorldGenConfig Config"+generator+"(");end=current.index("\n}",start)+2
        actual=current[current.index("{\n",start)+2:end-2];assert actual==body
        wrapper=current.index(factory);end_wrapper=current.index("\n}",wrapper)+2
        assert current[wrapper:end_wrapper]==factory+"\n{\n  const auto config=Config"+generator+"(ctx.Settings);\n  return MakeComposable(std::move(ctx),config);\n}"
        assert "if(descriptor->Create==Create"+generator+"){out=Config"+generator+"(settings);return true;}" in current
        start=projected.index("ComposableWorldGenConfig Config"+generator+"(");wrapper=projected.index(factory,start);end=projected.index("\n}",wrapper)+2
        projected=projected[:start]+original+projected[end:]
    start=projected.index("bool UWorldGeneratorRegistry::ReadComposableConfiguration(");end=projected.index("\n}\n\n",start)+4
    assert projected[:start]+projected[end:]==old[name]
    header=(ROOT/"src/WorldGen/Core/WorldGeneratorDescriptor.h").read_text(encoding="utf-8-sig")
    stripped=header.replace("struct ComposableWorldGenConfig;\n","")
    start=stripped.index("  // Reads the same configuration builder");end=stripped.index("  static int IndexOf",start)
    assert stripped[:start]+stripped[end:]==old["src/WorldGen/Core/WorldGeneratorDescriptor.h"]
    fixture=ROOT/"src/Test/TerrainQueuedConfigSourceFixture.h";test=fixture.read_text(encoding="utf-8-sig")
    config_path=ROOT/"src/WorldGen/Pipelines/ComposableWorldGenerator.h";config=config_path.read_text(encoding="utf-8-sig").split("struct ComposableWorldGenConfig\n{",1)[1].split("\n};",1)[0]
    fields=set(re.findall(r"\b(\w+)\{",config));assert fields==set(re.findall(r"\bc\.(\w+)",test)) and len(fields)==18
    result=read(base/"config.json");assert result["status"]=="PASS_SHARED_ACTUAL_FACTORY_CONFIG_ONLY_QUEUED_DOMAIN_OPEN"
    assert result["comparisons"]==24 and result["queries"]==192 and result["query_allocations"]==0
    assert len(result["cases"])==24 and all(c["all_configuration_members_equal"] and c["queries"]==8 and c["query_allocations"]==0 for c in result["cases"])
    assert result["unknown_descriptor_rejected"] and result["original_unknown_factory_fallback_preserved"]
    assert result["descriptor_bytes"]==56 and result["config_bytes"]==24
    assert not result["queued_plan_complete"] and not result["C08_complete"]
    failed=base.with_name("n14-m06-k02-creator-c08-config-r1")
    assert read(failed/"unit-build.outcome.json")["exit_code"]==1
    original_fixture=(failed/"failed-fixture.h").read_text(encoding="utf-8-sig")
    assert original_fixture.replace("*owner.BlockRegistry","owner.GetBlockRegistry()")==test
    reference(failed/"unit-build.outcome.json");reference(failed/"failed-fixture.h")
    reference(ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_QUEUED_CONFIG_FIXTURE_ADDENDUM_2026_12_12.json")
    routes=["config","generation","coop-direct","coop-worker","worker"]
    for name in routes:
        assert read(base/(name+".json"))["status"]!="FAIL";reference(base/(name+".json"))
    for name in routes+["desktop"]:
        assert read(base/(name+".outcome.json"))["exit_code"]==0
        for suffix in [".outcome.json",".stdout",".stderr"]:reference(base/(name+suffix))
    validate_record(read(base/"release-provenance.json"),source,base/"tested-Cubatarium.exe")
    assert hashlib.sha256((base/"tested-world_owned_storage_test.exe").read_bytes()).hexdigest()==execution["unit_exe_sha256"]
    for path in [fixture,config_path,contract_path,base/"registration.json",base/"execution.json",base/"execute.py",base/"release-provenance.json",base/"tested-world_owned_storage_test.exe",base/"tested-Cubatarium.exe",Path(__file__)]:reference(path)
    report={"status":"PASS_C08_SHARED_ACTUAL_FACTORY_CONFIG_PREREQUISITE_ONLY","source_sha256":source["sha256"],"six_factory_configuration_body_projections":True,"registry_defaults_descriptors_fallback_exact_projection":True,"descriptor_ABI_unchanged":True,"configuration_members_compared":18,"actual_factory_comparisons":24,"passive_queries":192,"passive_query_allocations":0,"refs":refs,"queued_plan_complete":False,"T02_complete":False,"C08_complete":False,"K02_complete":False,"full_S0_S6_complete":False,"next":"Use shared config with actual resolved captured settings/content to derive stage mask and write extent before dispatch. Plan lifetime/old outputs and full five-source join remain open."}
    with (base/"verification.json").open("x",encoding="utf-8",newline="\n") as output:json.dump(report,output,indent=2);output.write("\n")
    print(json.dumps({"status":report["status"],"refs":len(refs)}))


if __name__=="__main__":main()
