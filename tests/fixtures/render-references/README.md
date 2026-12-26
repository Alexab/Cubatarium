# Archived inputs for source-only rendering tests

Run `python -B tools/prepare_render_references.py --verify` at the repository root.
A checkout contains every input needed by the six reference test modules. They
work without a populated `bin`, a save, or the historical build directories.

To reproduce the archived inputs, use a checkout with the full Git history
and supply the root of the original QA archive. Use a fresh output directory.

```powershell
python -B tools/prepare_render_references.py --archive-root $archive --output build/review-render-inputs
git diff --no-index -- tests/fixtures/render-references/summary.json build/review-render-inputs/summary.json
```

The archive must provide the four files listed in `RAW` in the preparation
script. All four original SHA-256 digests are checked before extraction.
The script verifies every output against an independently pinned digest before
writing. It refuses to refresh or overwrite the checked-in fixtures.

* `greedy-961c30149.glsl` reproduces the original CRLF checkout. The later
  `greedy-b3c580729.glsl` and `legacy-item.glsl` preserve Git LF bytes. Each
  greedy version has its own post-fetch control SHA. Only the current shader
  and its corresponding control can enter the live overlay.
* The historical rat definition precedes wander pauses and ecology. The
  semantic comparison covers the entire definition after those additions.
* The camera fixture retains only the original eye coordinates from the
  ItemVisualPerfQA save. The S5 inspection receipt retains its original bytes.
  The summary and reconstruction retain their fields, with the original
  machine paths replaced by relative paths and deterministic JSON formatting.
  Geometry, textures, item definitions and material shaders come from the
  repository with their original byte checks.
* The isolated source tests do not certify GPU output. Native replay still
  requires the full archived receipts, live assets and build provenance.
