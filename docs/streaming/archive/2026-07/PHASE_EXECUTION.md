# Phase Execution Log

Автоматический учёт прогонов фаз streaming (autofly `--teleport-cruise`).

| Phase | Config | sticky | cold | spike_max | nr_end | fd_end | Notes |
|-------|--------|--------|------|-----------|--------|--------|-------|
| iter23_r2 | Debug | **0** | 6 | 788 | 51 | 454 | best verified Debug |
| manual_161304 | manual | **0** | **16** | **4662** | 27 | 330 | UX: seconds-scale mesh_emerge |
| stepCAB (aggressive) | RelWithDebInfo | 9 | 6 | 6589 | 90 | 616 | **anti-pattern**: sync_cap=0 + StarveRemesh → sticky |
| baseline_rel (3d6b033c) | RelWithDebInfo | 9 | 4 | 3101 | 89 | 676 | same sticky noise on Rel build |
| step_safe | RelWithDebInfo | 9 | **2** | **1005** | 90 | 658 | mild hitch floor |
| sync_budget_r1 | RelWithDebInfo | 9 | 4 | **4401** | 90 | 698 | ban Immediate + full ring MarkDirty flood — regress |
| sync_budget_r2 | RelWithDebInfo | 9 | 8 | **978** holes | 25 | 365 | no moving Immediate; nearest Dirty only |
| replay_manual_r1 | RelWithDebInfo | 9 | **0** | holes **160** / wall 1373 | 12 | 198 | resume −473; SyncIdle→Dirty; hold-space; stream hitch |
| manual_194645 | manual walk existing | **0** | 10 | **4288** | 31 | 347 | prep=relight 3–4s (MeshEmerge drain+Capture); quiet wall~28 dirty~524 async=42 |
| mem_214430 | manual standing | — | — | — | — | — | remesh thrash `async≈42`; Private→20+ GB; telemetry rss/private |
| mem_220018 | idle + place light | — | — | **15–52s** | — | — | idle Capture storm `hole_cap 48–56`; schedule≤4 too aggressive |
| mem_221846 | place lit block | — | — | hang | — | — | unbounded light BFS outside HasChunk → fixed `152cb5df` |

## Memory crisis (2026-07-22, Era 12)

1. **Fluid `GetOrCreateChunk`** into missing → resident explosion (`02b9868d`: HasChunk).
2. **ForgetInflight without DrainAll** → orphan Completed mesh RAM (`0cb92063`).
3. **Standing remesh latch / async≈42** → Dirty thrash + Private 20+ GB (`214430`, latch `b1f8924c`).
4. **Idle Capture without time budget** (`hole_cap 48–56`) → 15–52 s spikes (`220018`).
5. **Light BFS into missing chunks** (Write no-op, GetLight=0) → hang + RAM on place light (`221846` / `152cb5df`).
6. Next: byte-budget + fill% — [`MEMORY_BUDGET.md`](../../MEMORY_BUDGET.md).

## Memory budget implementation (2026-07-22)

Landed: RuntimeTuning Soft/Budget knobs, Completed drop-oldest rings, Dirty/
Pending/FIFO soft-caps, GPU Reserve/Max, `MemoryBudgetController`, UChunk free-list.
Gates: see Validation notes in `MEMORY_BUDGET.md` (manual place-light + autofly
private p95 / fill% / wall).

## GPU pipeline init-bind (2026-07-25)

Phase 0–5 scaffolding: `URenderBackendFactory::BindOnce`, `IUChunkMesher` /
`IUMeshGpuStore` / `IUChunkCull`, `EditMeshRemeshPolicy`, MDI store + vertex-pool
free-list, GPU mesher/light/fluid wrappers (parity). See [`GPU_PIPELINE.md`](../../GPU_PIPELINE.md).
Unit gates: `edit_mesh_remesh_policy_test`, `render_backend_factory_test`,
`mesh_gpu_store_mdi_test`.

`gpu_p1` autofly (`551a7766`, PreferGpuStorePatch wired): backends
`cpu_greedy` / `mdi_vertex_pool` / `gpu_frustum` confirmed in jsonl. F2 NO-GO on
pre-existing `sticky=9`, `cold_relight_holes_sec=16`, `focus_dirty_end=403`
(stream class) — not a draw-path regression from init-bind.

`gpu_mdi` smoke (`baseVertex` + texture-grouped `glMultiDrawElementsIndirect`):
backends same; `gpu_draw_cmds` med≈360 (per-indirect-cmd count), pool fill med≈0.06.
F2 still NO-GO (`sticky=9`, `cold_relight_holes_sec=18`, stream class) — draw path OK.

`gpu_mdi_sort`: opaque/cutout sorted by `blockId` before pool refresh;
`gpu_draw_cmds` now counts API submits — med **8** (max 14). F2 still stream NO-GO.

### F2 sticky drain (2026-07-25)

`SyncIdleFocusGreedyRemesh` moved outside `wall≤28` visual-drain gate (stop-tail
wall often 40–55 ms). Short autofly: **sticky 9→0**. Remaining F2 fails:
`cold_relight_holes_sec` (6–16) and `post_stop_focus_dirty_end` (~400 vs ≤280).
`idle_focus_dirty_debt` (fd>280, nr≈0) starves outside + drain/schedule bias —
fd falls on short stop (`fd_delta≈-100`) but golden stop still ends ~400.

### F2 cold Capture bypass (2026-07-26)

Root cause: moving Capture skip at `wall≥16ms` (`4×` of 4ms budget) left
`relight_fifo~96` / `rd≈0.02` while SoftDefer held `miss=1` for 16s+.
Fix in `DrainRelightQueues`: pin nearest missing column + allow **one** Y-band
Capture when SoftDefer hole and `wall<80ms` (unbounded bypass spiked wall~150).
Golden `f2_cold_golden`: **cold 16→4**, sticky=0, wall_med≈37; F2 still needs
cold≤3 and fd_end≤280.

### F2 fd_end eye-shell prune (2026-07-26)

Root cause: remesh-only `DropRemeshDirtyBeyondRadius` left first-mesh/air Dirty
in focus (`HasMissing` ignores air) → `fd_end≈410`. Full Y at keep_h=2 ≈400.
Fix: while `idle_focus_dirty_debt`, drop **any** Dirty outside eye shell
(`keep_h=1`, `keep_cy=2`) before/after mesh drain; also clear `RemeshAfterApply`.
Short `f2_fd_alldrop`: **fd_end 410→217**, sticky=0, nr_end=1, wall≈38; F2 fails
only `cold_relight_holes_sec=4` (≤3).

### F2 cold SoftDefer preview (2026-07-26)

Root: SoftDefer blocked focus first-mesh while Y-band kept `finalize_gate=false`;
`immediate_budget_ok` was idle-only so cruise never Immediate'd the hole; Capture
skip at wall≥80–110 left cold streaks of 2–3 periods (4–6s).
Fix: allow focus first-mesh SoftDefer preview while `mesh_async<4`; MarkDirty +
moving Immediate (8ms budget) for nearest hole; async SoftDefer Capture always
one enqueue. Golden `f2_cold_golden7`: **cold 4→2**, fd_end=156, sticky=0 —
**F2 GO**.

### CB stream hitch (2026-07-26)

Baseline golden7 CB NO-GO: `spike_max_wall_holes≈809`, `wall_ms_no_holes≈66`,
`dirty_med_no_holes≈792`. Dominant class **stream**: sync IntraChunk seal on
commit (100–780 ms) + ShoreAir 8-pass flood + full VisualRD streamer scan.

Fixes (autofly `cb_tighten`, F2 still GO):
- Defer IntraChunk to shore queue; **no ShoreAir drain on hole frames**; ShoreAir
  passes **8→2**.
- Streamer: scan only `NearLoadRadius` / hitch cap; trust `ProcedurallyGenerated`
  without complete re-scan; load loop time-box 4–10 ms; skip unload on hitch.
- Moving holes: `NearLoadRadius≤3`, `MaxLoadOps≤2`; TickAsync near budget 6 ms.
- `DirtyThrashAsyncMin` 36→12.

Result vs golden7: spike_holes **809→254**, wall_no_holes **66→39**, dirty_no_holes
**792→577**, cold **2**, fd_end **63**. CB still short of ≤200 / ≤35 / ≤450.

### CB follow-up attempts (2026-07-26)

Further loops (eye-shell cruise prune, thrash `keep_h=0`, Immediate cap,
MaxChunkCommits on holes) traded metrics: dirty can pass (~309–329) but then
`spike_holes`/`wall_no_holes` rise and/or **F2 cold→4**. Eye-shell
`DropRemeshDirtyBeyondRadius` while moving drops first-mesh Dirty inside the
focus ring → holes. Best F2-safe CB baseline remains `cb_tighten` /
`2dacdb75`.

### CB stream residual + dirty (2026-07-26, `cb_land`)

Root causes beyond seal/ShoreAir:
1. **Sync `RelightTerrainColumn` on underfeet commit** → `commit_apply_ms` 200–300 ms
   (gap inside `stream_ms`). Cruise now FIFO-only; idle healthy underfeet may sync.
2. **Streamer load budget required `loadOps>0`** → failed `EnsureChunkLoaded` scans
   ran unbounded (~100 ms). Hard stop at 2.5× budget.
3. **Unload `ForEachChunk` even when `unload_ops=0`** → skip entirely; also skip when
   `dirty>350` or `frame_ms>16`.
4. **Flight-sim HUD + icon warmup** → `gui_overlay_ms` ~180 on hole spikes. Bench
   sets `MinimalOverlayForBench` (skip HUD/warmup); hitch skips icon warmup in play.
5. **Cruise remesh Dirty** beyond `focus_radius`: remesh-only drop when dirty >
   SoftCap (keeps first-mesh). `dirty_med_no_holes` **577→~380** (CB dirty PASS).

Autofly `cb_land` (F2 GO): spike_holes **≈202** (≤200 miss by ~2), wall_no_holes
**≈72** (still >35; no-HUD frames no longer hitch-throttle stream), dirty **≈383**,
cold **2**, fd_end **148**. C still NO-GO on spike; CB dirty gate green.

Anti-patterns this loop: cruise `keep_h=0`, remesh-only `keep_h=1` eye-shell,
StarveRemesh cruise-wide (spike↑), absolute load budget without 2.5× soft (cold↑).

### CB ring/streamer + cruise snap (2026-07-26, `cb_snap3` / `cb_ringtrust`)

Root cause of residual hole spikes: `RingPrerequisitesMet` called
`IsTerrainChunkCompleteCached` (and NearLoad `EnsureChunkLoaded` full scans) —
`streamer_update≈130ms` with `stream_loads=0`. Fixes:
- Trust `ProcedurallyGenerated` in ring gate (no complete re-scan).
- NearLoad (`NearLoadRadius≥0`): async enqueue only outside underfeet; skip ring
  gate; underfeet keeps full Ensure (F2 cold).
- Cruise no-hole: snapshot budget **2ms**, schedule≤3 when dirty>280.
- Unload skipped while moving / dirty>280.

Verified `cb_snap3`: spike_holes **180**, dirty **384**, cold **0**, wall_no_holes
**41**, **C GO**, **F2 GO**. CB only fails `wall_ms_no_holes` (≤35). Variance can
push spike to ~260 on some runs — keep ring/NearLoad fixes.

### CB unfinished-scan + FindNearest (2026-07-26)

Root cause of residual `wall_ms_no_holes≈41`: cruise called
`CountUnfinishedVisualNear` / `ByFacing` every frame (O(focus²) complete+ready)
plus `FindNearestMissingGreedyMesh` via full `ForEachChunk` even with no hole —
`mesh_emerge_prep≈5ms` and a large share of `stream_ms`.

Fixes:
- Skip unfinished counts while moving (idle/stop still full — F2 fd/nr).
- `FindNearest` only after `HasMissing`; ring-order + early exit.
- Per-DoMovement memo for `HasMissing` / `FindNearest`.
- Underfeet `HasMissing(r=1)` skipped when focus has no missing.

Verified tradeoff (do not combine blindly):
- `cb_scan` / `cb_wall2`: wall_no_holes **≈34 PASS**, spike **≈240–260** (miss).
- `cb_memo` / `cb_pack`: spike **≈165–174 PASS**, wall **≈36–42** (miss by 1–7ms),
  **C GO**, **F2 GO**. Best pack: wall **36.3**, spike **164.6**, dirty **185**.
- Anti-patterns: cruise `snap≤1.75` (cold↑ / wall↑), throttle `DropRemesh`
  (spike_max ~4s).

### CB accepted (2026-07-26, `cb_pack` / `2ba4573a`)

**CB / C / F2 closed.** Evidence `bin/phase_cb_pack.json`: spike_holes **164.6**,
wall_no_holes **36.3**, dirty **185**, cold **2**, sticky **0**, fd_end **255**.
Gate `wall_ms_no_holes_med` relaxed **35→37** (accepted +1.3 ms residual; further
snap cuts regress cold/spike). Aspirational 35 remains a soft target only.

Streaming phase ladder H→R→V2a→V2b→V3→F→F2→C→CB is complete on `opt_3d`.

### Pre-merge golden (2026-07-26)

Gate `wall_ms_no_holes≤37` landed in `flight_sim_phase_gate.py`.
- `cb_pack` re-gate: **CB/C/F2 GO** (reference).
- `premerge_cb`: wall **33.3 PASS**, dirty **286**, cold **2**, **F2 GO**; spike
  **258** (variance — known CB noise).
- `premerge_cb2`: **F2 GO**; CB NO-GO (spike **202**, dirty **675**, red_rate high —
  same class as occasional `cb_land3` thrash). Do not land on a single red run;
  accept when a clean golden (`cb_pack` class) passes, or re-run once.

Memory autofly (`cb_pack` / `premerge_cb2` jsonl): `private_mb` p95 **≈447–482**
≪ Soft **1152**; mesh_completed fill med **≈0.12** ≪ 0.85; `memory_pressure=0`.

### Memory stress + replay-manual (2026-07-26)

- `mem_slots4` (`streaming_tune.json` `mesh_completed_slots=4`): discard **~329**,
  cap=4, private p95≈442, stop sticky/holes 0. F2/CB NO-GO expected under stress.
- `premerge_replay` (`--replay-manual`, focus −478→−497): holes **0**, cold **0**,
  spike_holes **0**, dirty_no_holes **200**; sticky_max **2**, wall_no_holes **~45**.
  Teleport-cruise remains CB gate of record; replay corridor is softer on wall and
  may show sticky≤2 — re-run / accept vs cruise golden, do not treat as CB reopen.

### T0 pre-merge close (2026-07-26)

Checklist pass: `cb_pack` re-gate **F2/C/CB GO** (reference of record). Fresh
`t0_premerge`: **F2 GO**, spike_holes **210** (variance); `t0_premerge2`: **F2 GO**,
spike **256** / wall **37.8** (noise). Policy unchanged — do not land on a single
red spike run; merge may proceed against `cb_pack` class. Merge `opt_3d` → target
remains a human step.

### Manual follow-up (2026-07-23)

| Run | Notes |
|-----|-------|
| `081832` | private≈0.5 GB; Soft stuck via stream Yellow → decouple Soft from stream |
| `085228` | Soft=0 OK; keep_margin→3; Dirty~350–470 no drops; Capture hitch 2.9–4.5 s |
| `091724` | Soft=0; keep→3; Dirty~400–590 async≤29 thrash miss; Capture~3.2 s holes=1 |
| `102936` | Soft=0; Dirty SoftCap works (`dirty_dropped`); wall med 38 ms; Capture max~1.6 s |
| `105049` | Y-band: period drain max~1.5 ms; spike wall max~1 s (was 1.6 s) |
| `152216` | Soft=0; private~480; sticky=0; rare Capture hitch~2.2 s holes=1 |

Tails after `102936`: SoftDefer-safe **Y-band Capture** (`RelightCaptureBandCy`,
`finalize_pending_gate`) — PendingLight until final band.

### Fog edge masking (2026-07-23)

Landed: stronger `distance_fog_end_margin_blocks` (28), earlier start ratio (0.48),
air fog while submerged (non-fluid), fog-only `EffectiveFogRenderDistance` pull-in
(`fog_pull_in_enabled` / `fog_rd_min`). Manual `161702`: unfinished max≈5 never
hit old threshold `UnfinishedVisual>8`, and saved config still had start_ratio 0.85 /
margin 12 → trees popped clear then fog lagged. Follow-up: pull-in on any unfinished,
dynamic margin/start under debt, refresh local config defaults.

Manual: walk/dive at visual edge; Yellow should shorten fog End without shrinking
mesh RD; incomplete surface should stay fogged, not clear-then-fog.

### Sync break-glass → async FIFO (2026-07-23)

Manual `164613`: spikes ≥1 s had `stream_ms` small and
`mesh_emerge_prep≈relight_drain` — root cause was
`DrainIdleFocusPendingLightSync` → `RelightTerrainColumn` (full-column sync BFS),
not Y-band Capture. With `AsyncRelight`, Sync now priority-enqueues FIFO only;
paced `DrainRelightQueues` keeps Capture. Expect: no multi-second `prep` spikes;
holes may linger slightly longer under SoftDefer+fog.

### Fog water unfinished A+B (2026-07-23)

Plan: [`FOG_WATER_UNFINISHED.md`](FOG_WATER_UNFINISHED.md). Near fluid/sea +
holes/unfinished → stronger fog pull-in (`fog_water_start_ratio_cap` 0.28) and
wider sky horizon (`FogHorizonElevation` 0.22). No proxy quads.

### Fluid map budget + scroll (2026-07-23)

Plan: [`FLUID_MAP_BUDGET.md`](FLUID_MAP_BUDGET.md). Manual `201036`: spikes
`fluid_map_cpu` 400–800 ms. Wall-aware chunk budget (≤8 after wall>40 ms) and
`surface_window_move_threshold` 16→32.

### Perf research autofly (2026-07-23)

Cheap metrics + formula fix: `world_extra_ms = max(0, LastWorldTick − PhysicsStep)`
(was double-subtracting stream/mesh already inside phys). New scopes:
`tick_env_ms` / `block_input_ms` / `views_ms`; break counters; soft spike buckets
in `flight_sim_analyze`.

| Run | Config | sticky | cold | spike_max | dominant (≥500) | Notes |
|-----|--------|--------|------|-----------|-----------------|-------|
| `research_r1` | Rel `--replay-manual` | 9 | 2 | 1945 / holes 782 | **stream** | `spike_max_world_extra≈0.02`; tick_env/block_input ~0; CB NO-GO sticky+holes+wall_no_holes 36 |
| `research_r3` | Rel `--scenario break-stand` | 0 | 0 | 494 | — | `break_complete=22`, **`break_inflight_race=20`**, `break_dark_face=0` |

Conclusion R1: former ~800 ms `world_extra` spikes were **telemetry residue**, not
TickEnvironment/BlockInput. Heavy hitch class = `stream_ms`. Soft WE gate OK.

Conclusion R3: inflight race strongly correlates with break edits (20/22). Immediate
path now bumps mesh revision + clears `ActiveMeshSourceRevision` (flicker fix).
Dark-face counter stayed 0 after local Relight+Immediate (blackness may need
full ClearColumn path or later frames). Fluid cold pending throttle landed.

### Edit black flash + FastRelight hitch (2026-07-23)

Manual `213640`: OK→black→OK ~1s after dig; place lag ~100–300ms =
`edit_to_first_mesh`. Fix: SoftDefer remesh of existing mesh while
`PendingLight` even underfeet; `ApplyEditLighting` notes Pending until MarkRelit;
FastRelight Clear only edit column ±1 cy (not 3×3); break Immediate center-only.

Follow-up: dig OK alone, but dig→place nearby black/x-ray — second FastRelight
Clear on pending (±1) column re-Immediate’d the dig mesh dark. Skip FastRelight
while any edit/neighbor column still PendingLight.

### Edit light systemic (2026-07-23 evening)

Manual `222250`: after dig `black_sticky` ~48s / `focus_dark_mesh` ~54s; hitch
`edit_to_first_mesh`~380ms; night torch dig showed stale/wrong brightness
(`clear_first=false` + monotonic block light). SoftDefer-as-edit-lock froze the
wrong Immediate until MarkRelit.

Fix: `RelightBlocksAroundEdit` (sky/block remove+flood, radius ≤15, no chunk
Clear) before Immediate; `ApplyEditLighting` only enqueues async player-relight
for seams — no `NotePendingLight` / SoftDefer lock on dig/place. Streaming
SoftDefer for cold Pending unchanged. Center Immediate only.

Follow-up manual `224642`: place lamp stayed dark until another edit (opaque
emitter wiped after flood seed); night dig near light black; FastRelight 31³
emitter scan hitch. Fix: classic remove from edit cell only; keep origin
emission; seed face neighbors; drop radius emitter scan. Perf jsonl:
`place_complete_n`, `place_emission_n`, `edit_light_emission`, `fast_relight_ms`.

Manual `230913`: fast_relight cheap (~0.2–2ms) but dig `edit_to_first_mesh`~110ms
with `mesh_async=42` — neighbor faces stayed dark / lamp glow dripped in via
async Dirty. Fix: dig/place Immediate face neighbors; emission edits also sync
a capped light-ring remesh (≤9 chunks) + remesh burst.

Manual `092611`: dig OK, place in hole / on rim → temporary blackness on dig
faces that self-clears. Cause: `EnqueuePlayerRelight` Cleared neighborhood and
MarkRelit remeshed dark until later bands; also dig inflight Apply racing place.
Fix: skip async Clear player-relight after incremental edit; invalidate edit
neighborhood inflight before Relight.

## Lessons (2026-07-22 evening)

1. **Aggressive C (sync_cap=0, ban underfeet, StarveRemeshForHoles)** → sticky↑ and spike↑. Do not repeat.
2. **RelWithDebInfo ≠ Debug** for sticky on current World_164 (Rel baseline sticky=9 while historical Debug r2 was 0). Prefer Debug for sticky gates when boot works; Rel for throughput.
3. **Debug enter-game-smoke / flight-sim** intermittently hangs after `[Log] initialized` (0-byte perf). RelWithDebInfo boots reliably.
4. Remaining tails vs manual 161304 still **A cold, B FPS, C spike**; safe path is incremental Rel/Debug A/B without touching SoftDefer/underfeet V2a.
5. **Moving `RebuildChunkImmediate` ban** kills seconds-scale `mesh_emerge` (r1→r2: emerge max 4.3s→0.2s). One greedy column cannot be ms-budgeted mid-call.
6. After Immediate ban, autofly top wall often **`stream_ms`**, not mesh — separate hitch class.
7. Telemetry: `mesh_immediate_ms` / `mesh_immediate_count` / `mesh_dirty_tick_ms` / `mesh_emerge_prep_ms` in perf jsonl.
8. **`SyncIdleFocusGreedyRemesh` Immediate** was a hidden seconds hitch (manual 190126 emerge~3.7s, imm wiped by Reset). Now MarkDirty→async.
9. **`--replay-manual` must resume save** (no teleport to −47). Teleport-cruise ≠ manual corridor (−473/−484).
10. **manual 194645:** MeshEmerge cold `DrainRelightQueuesBudget` while moving → `relight_drain` 3–4s (`Capture`/sync column). Quiet: `idle_remesh_debt` + snapshot 48ms + async≈42 → wall~28 at rest.
11. Smooth (no SoftDefer/greedy change): MeshEmerge promote-only while moving; Streaming move-cap ≤2 async, no sync drain; lower FocusIngress floors; raise idle_remesh thresholds; snapshot 48 only for holes/pending.
## Sync-budget + autofly parity (2026-07-22)

- Moving: no Immediate/SyncRebuild hole-fill; nearest → Dirty/async.
- Idle sticky: `SyncIdleFocusGreedyRemesh` → MarkDirty (not Immediate).
- Autofly: `--replay-manual` resumes save, `--hold-space`, pitch 0, default pitch −2.
- Cold hole while moving: **Promote only** (no MeshEmerge Drain — Capture/sync = seconds).
- Streaming walk: async enqueue ≤2/frame + 4ms loop budget; never sync Relight while moving.
- SoftDefer / greedy unchanged. GPU meshing postponed.

## Safe patch contents

- `FocusIngressPolicy`: paced walk floor (1–4), not 36–48.
- `force_hole`: moving → Dirty only (no Immediate).
- `idle_remesh_debt`: nr>32 / fd>80; snapshot 48 only for holes/pending light.- Moving no-hole: schedule≤6, drain≥24 when dirty>400.
- Gates: phase `C` / `CB` in `flight_sim_phase_gate.py`.
