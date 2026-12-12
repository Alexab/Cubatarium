"""Pin the remaining C08 production-input gap; this is source evidence only."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def inspect(root):
    paths = [
        "src/World/Chunks/TerrainCreationSource.h",
        "src/World/Chunks/ChunkManager.h",
        "src/World/Core/CooperativeTerrainInputSource.h",
        "src/World/Core/CooperativeTerrainDirectSource.h",
        "src/World/Core/WorldCooperativeOps.cpp",
        "src/World/Streaming/WorldStreaming.cpp",
        "src/World/Streaming/CooperativeTerrainHandoffSource.h",
        "src/World/Core/World.cpp",
        "src/World/Persistence/WorldPersistence.cpp",
        "src/World/Chunks/ChunkLoadScheduler.cpp",
    ]
    sources = {p: (root / p).read_text(encoding="utf-8-sig") for p in paths}
    context = sources[paths[0]]
    coop = sources[paths[4]]
    streaming = sources[paths[5]]
    handoff = sources[paths[6]]
    checks = {
        "context_explicitly_qualitative": "Qualitative caller evidence only" in context,
        "installed_source_explicitly_not_future": "this predicate supplies no future numeric cap" in context,
        "planned_getter_has_real_queued_inputs": all(s in coop for s in [
            "CooperativeTerrainBounds UWorldCooperativeSession::GetTerrainColumnBounds(",
            "Gen.GenColumnQueue.empty() && Gen.GenChunkQueue.empty()",
            "Gen.GenPatchMinX, x1 = Gen.GenPatchMaxX",
            "extents->synchronous_sample,false", "extents->worker_sample,true"]),
        "direct_source_is_retained_past": "Past direct producer declarations" in sources[paths[3]],
        "direct_publication_precedes_generate": coop.index("PublishDirectWriteSource(world); // Actual cooperative direct prewrite source.") < coop.index("world.WorldGen->GenerateColumn(entry.X, entry.Z);"),
        "handoff_getter_reads_actual_sources": all(s in streaming for s in [
            "out.input=world.CoopSession->ReadTerrainInputSource(world)",
            "out.direct=world.CoopSession->ReadTerrainDirectSource(world)",
            "out.worker=world.CoopSession->ReadTerrainWorkerSource(world)"]),
        "handoff_not_whole_terrain": "Direct edits, physics, records and" in handoff and "full frame/replacement union associations remain separate required sources" in handoff,
    }
    # Find callable occurrences in production, not declarations, fixture calls,
    # or the one existing out-of-line definition. This locates an actual edge
    # that must be supplied, rather than treating a test getter as integration.
    calls = []
    for path in sorted((root / "src/World").rglob("*.cpp")):
        for line, text in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
            if "GetTerrainColumnBounds(" in text:
                calls.append({"path": path.relative_to(root).as_posix(), "line": line, "text": text.strip()})
    checks["queued_plan_not_joined_in_production"] = len(calls) == 1 and "UWorldCooperativeSession::GetTerrainColumnBounds(" in calls[0]["text"]
    scopes = []
    for path in sorted((root / "src/World").rglob("*.cpp")):
        for line, text in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
            if "BeginTerrainProducerInput(" in text:
                scopes.append({"path": path.relative_to(root).as_posix(), "line": line})
    checks["twelve_actual_context_entry_sites"] = len(scopes) == 12
    refs = []
    for path in paths:
        data = (root / path).read_bytes()
        refs.append({"path": path, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})
    if not all(checks.values()):
        raise ValueError([name for name, passed in checks.items() if not passed])
    return {"checks": checks, "source_refs": refs, "planned_getter_occurrences": calls, "actual_context_entry_sites": scopes}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    evidence = inspect(root)
    report = {
        "status": "PASS_C08_T01_SOURCE_GAP_ONLY",
        "head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
        **evidence,
        "next_required": "T02: prove a checked retained-predecessor plus actual admitted-input model, including queued plans and retained old outputs, before implementing the numeric Terrain source.",
        "production_numeric_source_implemented": False,
        "runtime_or_release_verification": False,
        "C08_complete": False, "K02_complete": False, "M06_complete": False,
        "full_S0_S6_complete": False,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("x", encoding="utf-8", newline="\n") as output:
        json.dump(report, output, ensure_ascii=False, indent=2)
        output.write("\n")
    print(json.dumps({"status": report["status"], "source_files": len(evidence["source_refs"]), "actual_entry_sites": len(evidence["actual_context_entry_sites"]), "numeric_source_implemented": False}))


if __name__ == "__main__":
    main()
