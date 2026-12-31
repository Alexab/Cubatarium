# Repository working instructions

- Build and run the Windows desktop application with the `Release` configuration only. Do not build or launch `Debug`; a prior Debug startup hung, and Release is the required configuration for desktop verification.
- For desktop builds, use `cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8`.
- Run `tools/flight_sim_run.py` against the Release executable in `bin/Cubatarium.exe` for world loading and visual checks.

- Never merge branches using fast-forward. Every branch integration must create an explicit merge commit: use `git merge --no-ff`; never use `--ff` or `--ff-only`.

## Visual-stability gate

World visuals (no black chunks, holes or lighting errors) are a protected property. Any change under `src/World/**`, `src/Render/**` or `shaders/**` must pass these before it is merged into `develop`:

- **G0 (no GPU, CI workflow `G0 gate`):**
  - `python -B tools/validate_shaders.py` compiles every file under `shaders/` in its shipping define variants, links the runtime vertex/fragment pairs, compiles the self-contained embedded `#version` literals and the assembled face-mask compute shader, and rejects reserved identifiers. Runtime-assembled sources it cannot compile must be listed with a reason (`KNOWN_ASSEMBLED`), otherwise it fails.
  - `python -B tools/fixture_worlds.py --verify` checks the pinned gate worlds.
  - `python -B packaging/windows/installer/stage.py --check-config` verifies the stock Windows graphics and HUD settings before packaging.
  - `python -B tools/audio/sound_pack.py --verify` checks the pinned sound pack in `packaging/audio/` against `content/audio/sounds.json`.
  - From `tools/`: `python -B -m unittest test_validate_shaders test_run_visual_gate test_fixture_worlds test_engine_smoke_run test_engine_smoke_verdict test_engine_route_path_evidence test_compare_views test_gate_baseline test_shipping_config test_sound_pack`.
- **G1 (GPU machine):** `python -B tools/run_visual_gate.py` builds the test targets behind the CTest label `visual` and runs them. It fails on any failed, unbuilt or skipped test (exit code 77 means no GL context; that is not a pass) and when the labelled set differs from `CUBATARIUM_VISUAL_GATE_TESTS` at the end of `CMakeLists.txt`.
- **Toolchain:** the exact memory-accounting checks inside several gate tests (`StlSourceStorage::SupportedProfile`, `src/Core/Memory/StlSourceStorage.h`) pass only with the MSVC 14.52 STL used on the reference machine (Visual Studio 18). With another MSVC those tests fail even when their light and mesh checks pass; compare against `develop` on the same toolchain before calling a failure a regression.
- **Reference world:** the 0.0.4.2 acceptance world is pinned in `tests/fixtures/worlds/` (Git LFS; `manifest.json` holds the archive SHA-256 and the world fingerprint). Pass `--world World_261 --world-archive tests/fixtures/worlds/World_261.zip` to `tools/engine_smoke_run.py`; it restores `bin/worlds/World_261` when absent and refuses to overwrite a different world.
- **Generated fixtures.** With a Release build and a GL context, run `python -B tools/gate/make_fixture_worlds.py` to regenerate both seeds twice in temporary directories and compare their decoded block IDs with the pinned fingerprints. Use `--repeats 1` for a second machine. Both worlds use the 3D overworld generator, since the hills preset disables caves. To propose replacements, use `--candidate-dir build/new-worlds` with a fresh directory, review the archives and their separate manifest, and preserve the World_261 entry.
- **Flight evidence.** Run the commands below individually in a fresh artifact directory for each run. They launch `tools/flight_sim_run.py` with the Release executable, the stock configuration, fixed daylight, 24 inspection views, an out-and-back route and a 20-second stop. The original configuration is restored under the smoke lease. The runner retains the exercised copy for diagnosis. Review the component verdicts. `UNTESTED` (exit 2) is not an acceptance result. CTest alone does not establish image similarity or performance.

  ```powershell
  python -B tools/engine_smoke_run.py --world Gate_Shore --world-archive tests/fixtures/worlds/Gate_Shore.zip --gate-flight --artifacts build/gate/shore
  python -B tools/engine_smoke_run.py --world Gate_Hills --world-archive tests/fixtures/worlds/Gate_Hills.zip --gate-flight --artifacts build/gate/hills
  ```
- **Flight review.** Check `gate_counters` in `smoke-verdict.json` for transient visual alarms, the measured stationary hold and pending light in the final period. Keep each GPU's captures at the same viewport. With Pillow, NumPy and scikit-image installed, run `python -B tools/gate/compare_views.py build/gate/shore build/gate/shore-repeat` after a second run in a fresh directory. Without a reviewed JSON file of 24 per-view minima passed via `--thresholds`, the result is calibration data only (exit 2).
- **Baselines.** `python -B tools/gate/baseline.py check tools/gate/baselines/<file>.json <reference flight> <new flight>` scores the 24 views and the frame times against the baseline of that GPU. It passes only with an approved file (`"approved": true`, set after the user reviewed the numbers) and the reference flight the file was recorded from, which stays on that machine. After an intended picture change, record a new file from at least three flights of one build with `baseline.py record`.
- Do not change the guarded invariants (light certificates, column light readiness, geometry retained until light is ready, prior-lit hold, light-binding leases, the shader `discard` on a failed light fetch, underwater fog paging) without a green G1 before and after, one change per comparison.
- Do not add new evidence files (captures, JSON results) under `docs/`; keep them with the run artifacts.
