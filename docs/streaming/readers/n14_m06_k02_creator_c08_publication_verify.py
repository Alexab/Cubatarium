"""Verify actual physical queue publication,not unscheduled grid/global N."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"tools"))
from engine_build_provenance import source_snapshot,validate_record
def read(path):return json.loads(path.read_text(encoding="utf-8-sig"))
def block(text,start):
    opening=text.index("{",start);depth=1;end=opening+1
    while depth:
        if text[end]=="{":depth+=1
        elif text[end]=="}":depth-=1
        end+=1
    return text[start:end]

def main():
    base=ROOT/"build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-publication-r2"
    contract_path=ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_QUEUE_PUBLICATION_CONTRACT_2026_12_12.json"
    contract=read(contract_path);registration=read(base/"registration.json");source=source_snapshot(ROOT)
    assert source==registration["source"]
    execution=read(base/"execution.json");assert execution["status"]=="PASS_FROZEN_RELEASE_REAL_QUEUED_PUBLICATION" and execution["source_sha256"]==source["sha256"] and execution["source_frozen"]
    refs=[];old={};current={}
    def reference(path):
        data=path.read_bytes();refs.append({"path":str(path),"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()})
    for ref in contract["preimages"]:
        path=Path(ref["path"]);data=path.read_bytes();assert len(data)==ref["bytes"] and hashlib.sha256(data).hexdigest()==ref["sha256"]
        name=path.as_posix().split("/preimages/",1)[1];old[name]=path.read_text(encoding="utf-8-sig");current[name]=(ROOT/name).read_text(encoding="utf-8-sig");reference(path);reference(ROOT/name)
    name="src/World/Chunks/ChunkLoadScheduler.cpp";line="  populateRequest.outputSource.PublishPlannedInput(Populator.ReadQueuedInputSource(populateRequest));\n"
    assert current[name].replace(line,"")==old[name]
    assert current[name].index(line.strip())<current[name].index("auto worker =",current[name].index(line.strip()))
    name="src/WorldGen/Core/CooperativePopulateDispatch.h";line="  request.outputSource.PublishPlannedInput(populator->ReadQueuedInputSource(request));\n"
    assert current[name].replace(line,"")==old[name] and current[name].index(line.strip())<current[name].index("  pool.Enqueue(")
    name="src/WorldGen/Core/PipelineChunkPopulator.cpp";text=current[name];start=text.index("GenerationInputEnvironment UPipelineChunkPopulator::ReadQueuedInputEnvironment()");end=text.index("ChunkPopulateResult\nUPipelineChunkPopulator::Populate",start)
    assert (text[:start]+text[end:]).replace('#include "WorldGen/Core/WorldGeneratorDescriptor.h"\n',"")==old[name]
    assert "USettingsTextBudget settings_budget(request.settings);" in text and "config=ApplyPackPipelineMask(config);" in text and "GetWorldGenWriteExtents(input,config,mask)" in text
    assert "catch(...){/* Metadata refusal keeps the real input/work and rejects proof. */}" in text
    name="src/World/Chunks/GenerationColumnSourcePublication.h"
    for signature in ["  struct Summary\n","  Summary Read() const\n","  bool IsPublished(Ticket ticket,const GenerationColumnWriteSource &source) const\n"]:
        assert block(current[name],current[name].index(signature))==block(old[name],old[name].index(signature))
    assert "if(returned){s->plan={};s->finalized=true;}" in current[name]
    assert "if(value>=UINT64_MAX-out.columns)out.known=false" in current[name]
    name="src/World/Objects/ObjectLibrary.cpp";text=current[name]
    text=text.replace('#include "WorldGen/Core/GenerationQueuedInputSource.h"\n',"").replace('UObjectLibrary::UObjectLibrary() {AdvanceWorldGenMutableInputRevision();}\n',"").replace('UObjectLibrary::~UObjectLibrary() {AdvanceWorldGenMutableInputRevision();}\n',"")
    text=text.replace("  AdvanceWorldGenMutableInputRevision();\n","").replace(";AdvanceWorldGenMutableInputRevision();}",";}")
    assert text==old[name]
    assert "UObjectLibrary() noexcept" not in current["src/World/Objects/ObjectLibrary.h"]
    result=read(base/"publication.json");assert result["status"]=="PASS_REAL_QUEUED_INPUT_PUBLICATION_UNSCHEDULED_GRID_AND_JOIN_OPEN"
    cases={c["id"]:c for c in result["cases"]};assert set(cases)=={f"P{i:02}" for i in range(1,9)} and all(c["passed"] for c in cases.values())
    a=cases["P01"]["detail"];assert a["leased"]==8 and a["planned"]>0 and a["actual_preparing"]>0 and a["admitted_columns"]>=8
    assert cases["P02"]["detail"]["query_allocations"]==0 and cases["P02"]["detail"]["queries"]==8
    assert all(cases["P03"]["detail"].values()) and cases["P04"]["detail"]["finished_actual_columns"]==8 and cases["P04"]["detail"]["planned_after_finish"]==0
    assert cases["P05"]["detail"]["actual_install_and_retirement"]
    assert cases["P06"]["detail"]["metadata_refusal_attempts"]==1 and cases["P06"]["detail"]["library_constructor_refusal_caught"] and cases["P06"]["detail"]["library_constructor_requests"]==1 and cases["P06"]["detail"]["foreign_pin_rejected"]
    assert all(cases["P07"]["detail"].values())
    layout=result["layout"];assert layout["bank_added_bytes"]==576 and layout["bank_bytes"]==864 and layout["legacy_bank_bytes"]==288 and layout["slot_bytes"]==96
    assert layout["planned_source_bytes"]==72 and layout["environment_bytes"]==40 and layout["admitted_snapshot_bytes"]==96 and layout["root_bytes"]==872
    assert layout["lease_bytes"]==152 and layout["request_bytes"]==632 and layout["result_bytes"]==96 and layout["buffer_bytes"]==32 and layout["max_planned_weak_keys"]==16 and layout["mutable_revision_static_bytes"]==8
    assert layout["bank_weak_control_upper_bytes"]==8*(layout["registry_weak_control_bytes"]+layout["definition_weak_control_bytes"])
    routes=["publication","input","generation","coop-direct","coop-worker","worker","handoff","core"]
    for name in routes:
        assert read(base/(name+".json"))["status"]!="FAIL";reference(base/(name+".json"))
    for name in routes+["desktop"]:
        assert read(base/(name+".outcome.json"))["exit_code"]==0
        for suffix in [".outcome.json",".stdout",".stderr"]:reference(base/(name+suffix))
    diagnostic=base.with_name("n14-m06-k02-creator-c08-publication-r1");assert read(diagnostic/"publication.outcome.json")["exit_code"]==0
    for name in ["registration.json","publication.json","publication.outcome.json","publication.stdout","publication.stderr"]:reference(diagnostic/name)
    validate_record(read(base/"release-provenance.json"),source,base/"tested-Cubatarium.exe")
    assert hashlib.sha256((base/"tested-world_owned_storage_test.exe").read_bytes()).hexdigest()==execution["unit_exe_sha256"]
    for path in [ROOT/"src/WorldGen/Core/GenerationQueuedInputSource.h",ROOT/"src/Test/TerrainQueuedPublicationFixture.h",ROOT/"src/Blocks/BlockDefinitionStorage.cpp",contract_path,ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_QUEUE_PUBLICATION_REVIEW_ADDENDUM_2026_12_12.json",base/"registration.json",base/"execution.json",base/"execute.py",base/"release-provenance.json",base/"tested-world_owned_storage_test.exe",base/"tested-Cubatarium.exe",Path(__file__)]:reference(path)
    report={"status":"PASS_C08_REAL_PHYSICAL_QUEUE_PUBLICATION_ONLY","source_sha256":source["sha256"],"cases_complete":[f"P{i:02}" for i in range(1,11)],"old_populate_dispatch_consumer_and_actual_summary_projections":True,"layout":layout,"refs":refs,"physical_queue_publication_complete":True,"unscheduled_grid_complete":False,"queued_plan_complete":False,"T02_complete":False,"C08_complete":False,"K02_complete":False,"full_S0_S6_complete":False,"next":"Bind unscheduled grid suffix and full terrain/five-source union;reuse admitted physical queued source and preserved original actual-output roles."}
    with (base/"verification.json").open("x",encoding="utf-8",newline="\n") as output:json.dump(report,output,indent=2);output.write("\n")
    print(json.dumps({"status":report["status"],"refs":len(refs)}))

if __name__=="__main__":main()
