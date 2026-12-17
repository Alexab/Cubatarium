"""Verify twelve actual input bindings; full terrain/plan join stays open."""
import hashlib
import json
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/"tools"))
from engine_build_provenance import source_snapshot,validate_record


def read(path):return json.loads(path.read_text(encoding="utf-8-sig"))


def calls(source):
    result=[];cursor=0;token="BeginTerrainProducerInput("
    while (start:=source.find(token,cursor))>=0:
        begin=start+len(token);depth=1;end=begin
        while depth:
            if source[end]=="(":depth+=1
            elif source[end]==")":depth-=1
            end+=1
        body=source[begin:end-1];parts=[];stack=[];last=0
        for i,char in enumerate(body):
            if char in "({[":stack.append(char)
            elif char in ")}]":stack.pop()
            elif char=="," and not stack:parts.append(body[last:i]);last=i+1
        parts.append(body[last:]);result.append((start,end,parts));cursor=end
    return result


def main():
    base=ROOT/"build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c08-bindings-r1"
    contract_path=ROOT/"docs/streaming/S4_02_M06_K02_CREATOR_C08_TWELVE_INPUT_BINDINGS_CONTRACT_2026_12_12.json"
    contract=read(contract_path);registration=read(base/"registration.json");source=source_snapshot(ROOT)
    assert source==registration["source"]
    execution=read(base/"execution.json");assert execution["status"]=="PASS_FROZEN_RELEASE_TWELVE_INPUT_BINDINGS"
    assert execution["source_frozen"] and execution["source_sha256"]==source["sha256"]
    refs=[]
    def reference(path):
        data=path.read_bytes();refs.append({"path":str(path),"bytes":len(data),"sha256":hashlib.sha256(data).hexdigest()})
    count=0;projections=[]
    for ref in contract["preimages"]:
        path=Path(ref["path"]);data=path.read_bytes()
        assert len(data)==ref["bytes"] and hashlib.sha256(data).hexdigest()==ref["sha256"]
        relative=path.as_posix().split("/preimages/",1)[1];reference(path);reference(ROOT/relative)
        if not relative.startswith("src/World/"):continue
        before=path.read_text(encoding="utf-8-sig");after=(ROOT/relative).read_text(encoding="utf-8-sig")
        original=calls(before);current=calls(after);assert len(original)==len(current)
        projected=after
        for (old_start,old_end,old_args),(new_start,new_end,new_args) in reversed(list(zip(original,current))):
            assert len(old_args)==1 and len(new_args)==2
            assert "".join(old_args[0].split())=="".join(new_args[0].split())
            assert new_args[1].strip()
            projected=projected[:new_start]+before[old_start:old_end]+projected[new_end:]
        assert projected==before
        count+=len(current);projections.append({"path":relative,"bindings":len(current),"everything_except_numeric_argument_exact":True})
    assert count==12 and len(contract["rows"])==12
    helper=(ROOT/"src/Test/TerrainCreatorGenerationContextFixture.h").read_text(encoding="utf-8-sig")
    assert "if(kind!=Kind::None){const auto numeric=chunks.ReadTerrainAdmittedColumnSource();okay&=bool(numeric.ColumnsUpper())&&chunks.IsTerrainAdmittedColumnSourceCurrent(numeric);}" in helper
    routes=["numeric","public","generation","sync-io","async-io","physics","coop-direct","coop-worker","coop-disk","coop-recovery"]
    for name in routes:
        report=read(base/(name+".json"));assert report["status"]!="FAIL"
        reference(base/(name+".json"))
    for name in routes+["desktop"]:
        assert read(base/(name+".outcome.json"))["exit_code"]==0
        for suffix in [".outcome.json",".stdout",".stderr"]:reference(base/(name+suffix))
    validate_record(read(base/"release-provenance.json"),source,base/"tested-Cubatarium.exe")
    assert hashlib.sha256((base/"tested-world_owned_storage_test.exe").read_bytes()).hexdigest()==execution["unit_exe_sha256"]
    for path in [contract_path,base/"registration.json",base/"execution.json",base/"execute.py",base/"release-provenance.json",base/"tested-world_owned_storage_test.exe",base/"tested-Cubatarium.exe",Path(__file__)]:reference(path)
    result={"status":"PASS_C08_TWELVE_NUMERIC_INPUT_BINDINGS_ONLY","source_sha256":source["sha256"],"actual_bound_entries":count,"source_projections":projections,"original_known_unsupported_guards_unchanged":True,"only_production_changes_numeric_input_arguments":True,"routes_pass":routes,"refs":refs,"T02_complete":False,"C08_complete":False,"K02_complete":False,"full_S0_S6_complete":False,"remaining":"Queued/unscheduled plan domains,complete terrain numeric union,lifecycle and same-world/frame/clock/context five-source join remain mandatory. No source map or isolated route closes C08."}
    with (base/"verification.json").open("x",encoding="utf-8",newline="\n") as output:json.dump(result,output,indent=2);output.write("\n")
    print(json.dumps({"status":result["status"],"bindings":count,"refs":len(refs)}))


if __name__=="__main__":main()
