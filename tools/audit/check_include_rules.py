#!/usr/bin/env python3
"""Module boundary and full DAG include rules.

Enforces:
1. World -> Render boundary (only World/Mesh adapter and shrinking ALLOWLIST_CPP).
2. Reverse Render -> World/Streaming|Lighting|World.h boundary (hard-gated via
   shrinking REVERSE_ALLOWLIST; any new edge fails CI).
3. Full engine layer DAG rules:
   - Core ↛ * (except Core, ThirdParty)
   - ThirdParty ↛ * (except ThirdParty)
   - Gpu ↛ * (except Gpu, Core, ThirdParty)
   - Blocks ↛ App, Render, Game, Creatures, WorldGen, Gui (burn-down allowlist)
   - Content ↛ App, Gui
   - WorldGen ↛ App, Gui, Render
   - World ↛ App, Gui
   - Render ↛ App, Gui, World/Core/World.h
   - Gui ↛ World/Core/World.h, App/Application.h, Game/GameSession.h (burn-down)
"""

from __future__ import annotations

import re
import sys
try:
    from .cpp_lex import mask_cpp
except ImportError:
    from cpp_lex import mask_cpp
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SRC_ROOT = REPO_ROOT / "src"
WORLD_SRC = SRC_ROOT / "World"
RENDER_SRC = SRC_ROOT / "Render"
MESH_ADAPTER = WORLD_SRC / "Mesh"
INCLUDE_RE = re.compile(r'#include\s+"([^"]+)"')

# Hard reverse allowlist (P2.6): Render must not add new edges to
# World/Streaming/*, World/Lighting/*, or World/Core/World.h.
# Burn down entries in Phases 5-6; never add new entries.
REVERSE_ALLOWLIST: set[tuple[str, str]] = {
    ("src/Render/Diagnostics/ChunkMeshDirtyForensicTrace.cpp", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Engine/CreatureDrawPass.cpp", "World/Lighting/IULightingPipeline.h"),
    ("src/Render/Engine/CreatureDrawPass.cpp", "World/Lighting/LightUtil.h"),
    ("src/Render/Engine/CreatureLightCache.h", "World/Lighting/SceneLightSample.h"),
    ("src/Render/Engine/FluidSurfaceMap.cpp", "World/Streaming/OceanCruisePolicy.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Lighting/IULightingPipeline.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Lighting/LightUtil.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Lighting/RelightInputValidation.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Streaming/ColumnFlowExecutor.h"),
    ("src/Render/Engine/GeometryEngine.cpp", "World/Streaming/VisualObligationPolicy.h"),
    ("src/Render/Engine/GreedyGpuPublication.cpp", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Engine/UnderwaterFogPass.cpp", "World/Lighting/LightUtil.h"),
    ("src/Render/Engine/UnderwaterFogPass.cpp", "World/Streaming/OceanCruisePolicy.h"),
    ("src/Render/Gl/PersistentComputeStorage.h", "World/Lighting/GpuBlocklightFlood.h"),
    ("src/Render/Lighting/BoundSectionLightCapture.h", "World/Lighting/SectionLightVolume.h"),
    ("src/Render/Lighting/SectionLightAtlas.h", "World/Lighting/SectionLightVolume.h"),
    ("src/Render/Lighting/SectionRenderLightBinding.h", "World/Lighting/SectionRenderLightSnapshot.h"),
    ("src/Render/Mesh/AsyncMeshBuilder.cpp", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Mesh/ChunkDirtySet.cpp", "World/Streaming/RelightFifoPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Lighting/LightCalculationSettlement.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/AntiFlickerPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/DependencyStampBuilder.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/EnterVisualWarmupPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/LeadingLightColumn.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/MeshDeliveryBudget.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/MeshLitGate.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/RelightFifoPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/SoftDeferEmptyPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/StreamIngressPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/VisualObligationPolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.cpp", "World/Streaming/VisualStagePolicy.h"),
    ("src/Render/Mesh/ChunkMeshCache.h", "World/Streaming/ChunkRenderDemand.h"),
    ("src/Render/Mesh/ChunkMeshCache.h", "World/Streaming/MeshWorkAdmission.h"),
    ("src/Render/Mesh/ChunkMeshCache.h", "World/Streaming/StreamIngressPolicy.h"),
    ("src/Render/Mesh/DirtyRepairDomain.h", "World/Streaming/MeshDeliveryBudget.h"),
    ("src/Render/Mesh/GpuGreedyFaceExtract.h", "World/Lighting/LightUtil.h"),
    ("src/Render/Mesh/GreedyMesher.cpp", "World/Lighting/LightUtil.h"),
    ("src/Render/Mesh/MeshCaptureStore.h", "World/Streaming/WorkToken.h"),
    ("src/Render/Mesh/MeshCaptureWorker.h", "World/Streaming/WorkToken.h"),
    ("src/Render/Mesh/MeshLightSampling.h", "World/Lighting/LightUtil.h"),
}

FORBIDDEN_REVERSE_PREFIXES = (
    "World/Streaming/",
    "World/Lighting/",
    "World/Core/World.h",
)

# Legacy .h violations; reduced to 0 in P2.2.
ALLOWLIST_H: set[tuple[str, str]] = set()

# Legacy .cpp World->Render violations; burn down entries, never add new ones.
ALLOWLIST_CPP: set[tuple[str, str]] = {
    ("src/World/Core/World.cpp", "Render/Backend/RenderBackendFactory.h"),
    ("src/World/Diagnostics/BlockInspectDiagnostics.cpp", "Render/Engine/GeometryEngine.h"),
    ("src/World/Streaming/ChunkEmergeCoordinator.cpp", "Render/Mesh/GpuMeshPipeline.h"),
    ("src/World/Streaming/ChunkEmergeCoordinator.cpp", "Render/Mesh/MeshCaptureWorker.h"),
}

# Burn-down allowlist for upper-layer DAG rules; reduced to 0 in P4.1.
DAG_ALLOWLIST: set[tuple[str, str]] = set()

KNOWN_MODULES = {
    "Activity",
    "App",
    "Audio",
    "Blocks",
    "Commands",
    "Console",
    "Content",
    "Core",
    "Creatures",
    "Diagnostics",
    "Game",
    "Gpu",
    "Gui",
    "Items",
    "Navigation",
    "Pose",
    "Render",
    "ResourcePacks",
    "Test",
    "ThirdParty",
    "World",
    "WorldGen",
}


def is_mesh_adapter(rel_posix: str) -> bool:
    return rel_posix.startswith("src/World/Mesh/")


def _target_module(inc: str) -> str | None:
    if "/" not in inc:
        return None
    top = inc.split("/", 1)[0]
    return top if top in KNOWN_MODULES else None


def _is_forbidden_dag_include(src_module: str, inc: str, rel_posix: str = "") -> str | None:
    dst = _target_module(inc)
    if rel_posix.startswith("src/World/IO/") and inc.startswith("World/Persistence/"):
        return "World/IO must not include World/Persistence (break Persistence <-> IO cycle)"
    if rel_posix == "src/World/Persistence/WorldPersistence.h":
        if inc.startswith("World/Streaming/"):
            return f"WorldPersistence.h must not include {inc} (break Persistence <-> Streaming header cycle)"
    if rel_posix == "src/World/Persistence/WorldPersistence.cpp":
        if dst in ("Creatures", "Game", "WorldGen") or inc.startswith("World/View/"):
            return f"WorldPersistence.cpp must not include {inc} (metadata belongs in WorldMetadataStore)"
        if inc in (
            "World/Streaming/ChunkRenderDemand.h",
            "World/Streaming/ColumnFlowScheduler.h",
            "World/Streaming/EnterVisualWarmupPolicy.h",
            "World/Streaming/NearFovWorkPriority.h",
            "World/Streaming/RelightCaptureQueue.h",
            "World/Streaming/RelightFifoPolicy.h",
            "World/Streaming/RequiredWorldDomain.h",
            "World/Streaming/SoftDeferEmptyPolicy.h",
        ):
            return f"WorldPersistence.cpp must not include {inc} (relight queue belongs in World/Lighting/TerrainRelightQueue)"
    if src_module == "Core":
        if dst and dst not in ("Core", "ThirdParty"):
            return "Core must not include upper modules"
    elif src_module == "ThirdParty":
        if dst and dst != "ThirdParty":
            return "ThirdParty must not include project modules"
    elif src_module == "Gpu":
        if dst and dst not in ("Gpu", "Core", "ThirdParty"):
            return "Gpu must not include upper modules"
    elif src_module == "Blocks":
        if dst in ("App", "Render", "Game", "Creatures", "WorldGen", "Gui"):
            return f"Blocks must not include {dst}"
    elif src_module == "Items":
        if dst in ("Render", "Gpu", "App", "Gui"):
            return f"Items must not include {dst}"
    elif src_module == "Content":
        if dst in ("App", "Gui"):
            return f"Content must not include {dst}"
    elif src_module == "WorldGen":
        if dst in ("App", "Gui", "Render"):
            return f"WorldGen must not include {dst}"
    elif src_module == "World":
        if dst in ("App", "Gui"):
            return f"World must not include {dst}"
    elif src_module == "Render":
        if dst in ("App", "Gui"):
            return f"Render must not include {dst}"
        if inc == "World/Core/World.h":
            return "Render must not include World/Core/World.h (use IUWorldRenderReadModel)"
    elif src_module == "Gui":
        if (
            inc
            in (
                "World/Core/World.h",
                "World/Items/WorldItemSystem.h",
                "Game/Survival/SurvivalSystems.h",
                "App/Application.h",
                "Game/GameSession.h",
            )
            or inc.startswith("World/Persistence/")
        ):
            return f"Gui must not include {inc} (use view-models/interfaces)"
    return None


def scan_world_render_includes() -> list[dict[str, str | int]]:
    violations: list[dict[str, str | int]] = []
    if not WORLD_SRC.exists():
        return violations
    for fp in sorted(WORLD_SRC.rglob("*")):
        if fp.suffix not in (".h", ".cpp"):
            continue
        rel = fp.relative_to(REPO_ROOT).as_posix()
        if is_mesh_adapter(rel):
            continue
        allowlist = ALLOWLIST_H if fp.suffix == ".h" else ALLOWLIST_CPP
        for line_no, line in enumerate(
            mask_cpp(fp.read_text(encoding="utf-8", errors="ignore"), strings=False).splitlines(), start=1
        ):
            match = INCLUDE_RE.search(line)
            if not match:
                continue
            inc = match.group(1)
            if not inc.startswith("Render/"):
                continue
            key = (rel, inc)
            if key in allowlist:
                continue
            violations.append(
                {
                    "file": rel,
                    "line": line_no,
                    "include": inc,
                    "kind": fp.suffix,
                }
            )
    return violations


def scan_render_world_reverse() -> list[dict[str, str | int]]:
    """Q10/P2.6: Render -> World streaming/lighting/World.h edges (hard-gated)."""
    violations: list[dict[str, str | int]] = []
    if not RENDER_SRC.exists():
        return violations
    for fp in sorted(RENDER_SRC.rglob("*")):
        if fp.suffix not in (".h", ".cpp"):
            continue
        rel = fp.relative_to(REPO_ROOT).as_posix()
        for line_no, line in enumerate(
            mask_cpp(fp.read_text(encoding="utf-8", errors="ignore"), strings=False).splitlines(), start=1
        ):
            match = INCLUDE_RE.search(line)
            if not match:
                continue
            inc = match.group(1)
            if not any(inc.startswith(p) or inc == p for p in FORBIDDEN_REVERSE_PREFIXES):
                continue
            key = (rel, inc)
            if key in REVERSE_ALLOWLIST:
                continue
            violations.append(
                {
                    "file": rel,
                    "line": line_no,
                    "include": inc,
                    "kind": "reverse",
                }
            )
    return violations


def scan_dag_layer_rules() -> list[dict[str, str | int]]:
    """P2.6: Full engine module DAG rules across src/<Module>/**."""
    violations: list[dict[str, str | int]] = []
    src_root = REPO_ROOT / "src"
    if not src_root.exists():
        return violations
    checked_modules = (
        "Core",
        "ThirdParty",
        "Gpu",
        "Blocks",
        "Items",
        "Content",
        "WorldGen",
        "World",
        "Render",
        "Gui",
    )
    for mod in checked_modules:
        mod_dir = src_root / mod
        if not mod_dir.exists():
            continue
        for fp in sorted(mod_dir.rglob("*")):
            if fp.suffix not in (".h", ".cpp"):
                continue
            rel = fp.relative_to(REPO_ROOT).as_posix()
            for line_no, line in enumerate(
                mask_cpp(fp.read_text(encoding="utf-8", errors="ignore"), strings=False).splitlines(),
                start=1,
            ):
                match = INCLUDE_RE.search(line)
                if not match:
                    continue
                inc = match.group(1)
                reason = _is_forbidden_dag_include(mod, inc, rel)
                if not reason:
                    continue
                if (rel, inc) in DAG_ALLOWLIST:
                    continue
                violations.append(
                    {
                        "file": rel,
                        "line": line_no,
                        "include": inc,
                        "kind": f"dag:{mod}",
                        "reason": reason,
                    }
                )
    return violations


def main() -> int:
    violations = scan_world_render_includes()
    reverse = scan_render_world_reverse()
    dag = scan_dag_layer_rules()
    failed = False
    if violations:
        failed = True
        print(f"check_include_rules: {len(violations)} NEW violation(s) (World -> Render):")
        for v in violations:
            print(f"  {v['file']}:{v['line']}: #include \"{v['include']}\" ({v['kind']})")
    if reverse:
        failed = True
        print(f"check_include_rules: {len(reverse)} NEW violation(s) (Render -> World streaming/lighting/World.h):")
        for v in reverse:
            print(f"  {v['file']}:{v['line']}: #include \"{v['include']}\" ({v['kind']})")
    if dag:
        failed = True
        print(f"check_include_rules: {len(dag)} NEW DAG layer violation(s):")
        for v in dag:
            print(f"  {v['file']}:{v['line']}: #include \"{v['include']}\" [{v['reason']}]")
    if failed:
        return 1
    allow_count = len(ALLOWLIST_H) + len(ALLOWLIST_CPP)
    print(
        f"check_include_rules: ok (World/Mesh adapter exempt; "
        f"world->render allowlist={allow_count}; "
        f"render->world reverse allowlist={len(REVERSE_ALLOWLIST)}; "
        f"dag burn-down allowlist={len(DAG_ALLOWLIST)})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
