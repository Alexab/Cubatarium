# Isolated Windows resource sampler

The Python 3.14.7 selected by `LOCAL_ENV.ps1` lacks `psutil`. Its local pip HTTP cache contains the compatible `psutil-7.2.2-cp37-abi3-win_amd64.whl`. The wheel is 137,737 bytes and its SHA-256 is `eb7e81434c8d223ec4a219b5fc1c47d0417b12be7ea866e24fb5ad6e84b3d988`.

Run from the isolated worktree in a PowerShell with `LOCAL_ENV.ps1` loaded. Choose a new directory under that worktree's `build`. If the pip cache has moved, use a local copy of the same wheel with the recorded SHA-256.

```powershell
$cacheBody = Join-Path $env:LOCALAPPDATA 'pip/Cache/http-v2/f/e/b/b/3/febb3f4baa1e932bd4c408e5201aff694a4250bba77d4eae6554f924.body'
$wheelHash = 'eb7e81434c8d223ec4a219b5fc1c47d0417b12be7ea866e24fb5ad6e84b3d988'
$samplerDir = Join-Path (Get-Location).Path 'build/s6-06-psutil-repro'
if (Test-Path -LiteralPath $samplerDir) { throw 'Select a new sampler directory' }
if ((Get-FileHash -LiteralPath $cacheBody).Hash -ne $wheelHash) { throw 'Unexpected cache payload' }
New-Item -ItemType Directory -Path $samplerDir | Out-Null
$wheel = Join-Path $samplerDir 'psutil-7.2.2-cp37-abi3-win_amd64.whl'
Copy-Item -LiteralPath $cacheBody -Destination $wheel
$requirements = Join-Path $samplerDir 'requirements.txt'
Set-Content -LiteralPath $requirements -Value ("psutil==7.2.2 --hash=sha256:" + $wheelHash) -Encoding ascii
python -B -m venv (Join-Path $samplerDir 'venv')
if ($LASTEXITCODE -ne 0) { throw 'venv setup failed' }
$samplerPython = Join-Path $samplerDir 'venv/Scripts/python.exe'
& $samplerPython -I -B -m pip --isolated --disable-pip-version-check install --no-index --no-cache-dir --no-deps --require-hashes --find-links $samplerDir -r $requirements
if ($LASTEXITCODE -ne 0) { throw 'psutil installation failed' }
```

Run this smoke check with the isolated interpreter and retain its JSON.

```powershell
@'
import json
import math
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path.cwd() / "tools"))
import flight_sim_run
import psutil

assert sys.prefix != sys.base_prefix
assert Path(psutil.__file__).resolve().is_relative_to(Path(sys.prefix).resolve())
child_program = """
import json, psutil, sys, time
from pathlib import Path
data = bytearray(8 * 1024 * 1024)
for index in range(0, len(data), 4096):
    data[index] = 1
process = psutil.Process()
memory = process.memory_info()
cpu = process.cpu_times()
Path(sys.argv[1]).write_text(json.dumps(dict(
    allocated_bytes=len(data), working_set_bytes=memory.rss, private_bytes=memory.private,
    user_cpu_seconds=cpu.user, system_cpu_seconds=cpu.system)), encoding="utf-8")
time.sleep(3.25)
"""
python = [sys.executable, "-I", "-B", "-c"]
with TemporaryDirectory() as work:
    receipt = Path(work) / "child.json"
    with patch.object(flight_sim_run, "kill_cubatarium_orphans", side_effect=AssertionError("Owned child timed out")):
        code, monitor = flight_sim_run.run_with_timeout([*python, child_program, str(receipt)], Path(work), 15)
        off_code, off = flight_sim_run.run_with_timeout([*python, "pass"], Path(work), 10, sample_resources=False)
    child = json.loads(receipt.read_text(encoding="utf-8"))
assert code == off_code == 0 and monitor["available"] and not monitor["timed_out"]
assert monitor["sample_count"] >= 2
assert all(sample["app_rss_mb"] > 0 and math.isfinite(sample["app_cpu_one_core_percent"])
           and sample["app_cpu_one_core_percent"] >= 0 for sample in monitor["samples"])
assert child["working_set_bytes"] >= child["allocated_bytes"] and child["private_bytes"] >= child["allocated_bytes"]
assert not off["available"] and off["sample_count"] == 0 and off["unavailable_reason"] == "disabled_by_user"
print(json.dumps(dict(schema="engine-flight-resource-sampler-smoke.v1", status="PASS",
                      scope="owned Python child only", python_version=sys.version.split()[0],
                      psutil_version=psutil.__version__, child_memory_receipt=child,
                      resource_sampler=monitor, disabled_control=off), indent=2, allow_nan=False))
'@ | & $samplerPython -B - > (Join-Path $samplerDir 'resource-sampler-smoke.json')
if ($LASTEXITCODE -ne 0) { throw 'Sampler smoke test failed' }
```

The smoke calls the existing flight sampler on its own Python child. The child touches 8 MiB, records its own Windows working set and private bytes, and exits normally. The sampler records CPU and working-set samples. The separate disabled control returns `disabled_by_user` and zero samples.

The initial receipt `build/s6-06-psutil/resource-sampler-smoke.json` has SHA-256 `c6624d34695bd253bf976544f2eddde8921cb6eee2d575fee9b94648524bed4b`. It records three samples, 1.5% of one logical core on the first sample, a 25,378,816-byte working set and 18,464,768 private bytes in the child receipt. The documented reproduction also passed with three samples, a 25,374,720-byte working set and 18,497,536 private bytes. Its receipt is `build/s6-06-psutil/resource-sampler-recipe-smoke.json`, SHA-256 `cc8506bafed679020d1638b4e6091ebd1fbcaec2aa1a972b65ddea9b90cd8df7`.

Private bytes are measured by the child for this smoke check. The existing flight sampler's archive continues to report the working set as RSS. The base Python still lacks `psutil`. A later matched capture can invoke the existing runner with `$samplerPython` and the required Release scenario flags. Record both runs with the same sampler and diagnostic settings. Engine startup, memory budgets and matched performance acceptance remain open.
