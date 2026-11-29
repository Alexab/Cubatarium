# S6.06 offline comparison for the frozen frontier row

`tools/engine_frontier_performance.py` compares the existing `fly_only_wall_ms_med` from two native Windows Release archives of the frozen `frontier` row. The metric is the analyzer's median wall time over flight periods. The result covers this metric only and leaves the matrix performance component `UNTESTED`. The tool reads archives and prints a separate verdict.

## Before the candidate run

1. Keep the S6.05 freeze and the full baseline archive. Record the baseline host and cache procedure from the run. The tool joins the recorded actual backend, Release provenance, diagnostic environment, renderer and tool identities, exact save and effective configuration hashes, and the observed ordered route from the frozen starting pose.
2. Record approval as `engine-frontier-performance-approval.v1`. Supply `approved_by`, `approved_at_utc`, `matrix_freeze_sha256`, `baseline_run_sha256` for the complete baseline receipt file, and `metric` set to `fly_only_wall_ms_med`. Set `minimum_steady_periods`, `maximum_ms` and `maximum_baseline_ratio` before launch. The candidate must meet both limits. The first is absolute and the second is the candidate median divided by the pinned baseline median.
3. Preserve the approval SHA-256 independently of the candidate archive, for example in the approved release plan. Capture this SHA and the run start from the launcher before starting the candidate. For a completed run, seal both UTC timestamps and SHA-256 of every required artifact in its receipt. Operator approval and launch timestamps come from that external record.

Each archive's `performance-run.json` uses `engine-frontier-performance-run.v1` and contains `started_at_utc`, `finished_at_utc`, `cache_protocol`, `host`, and `artifact_sha256`. The candidate also contains the prelaunch `approval_sha256`. The host fields are `host_id`, `cpu`, `gpu`, `memory_bytes`, `storage_profile` and `power_profile`. Use a stable identifier for the physical machine and record the same storage, cache and power procedure on both runs.

Under `artifact_sha256` use archive-relative paths for `route.json`, `bot-route.json`, `config.original.json`, `legacy-gates.json`, `flight_sim_report.json`, `diagnostic_bot.jsonl`, `smoke-verdict.json` and the exact `logs/perf_*.jsonl` named in the reports. Capture directories may differ because output archives are isolated.

```powershell
python -B tools/engine_frontier_performance.py --freeze <frozen-matrix> --baseline <baseline-archive> --candidate <candidate-archive> --approval <approved-plan> --approval-sha256 <independently-pinned-sha256>
```

Exit codes are 0 for the scoped `PASS`, 1 for `FAIL` and 2 for `UNTESTED`.

## Archived frontier proof and remaining measurements

The read-only inspection of `build/desktop-msvc/s1-capture-receipt-frontier-rd4-20261120-native` found 55.2037 ms and 41 steady periods. The observed backend was desktop OpenGL with GPU greedy meshing, an MDI vertex pool, GPU frustum culling and Full lighting. The archived run lacks a recorded host receipt and reports an unknown runtime cache mode. The startup operation duration is absent and the Windows resource sampler reports `ModuleNotFoundError`. The existing verdict stays `UNTESTED`. Numeric limits, a preapproved matched baseline, startup timings, memory measurements, frame-latency distribution and the full S6.06 performance verdict remain open.
