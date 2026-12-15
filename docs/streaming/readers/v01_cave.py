"""Run the actual smoke CLI and stop at the flight_sim_run process boundary."""
import json
import sys
import uuid
from pathlib import Path
from unittest.mock import patch

D = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(D.parents[1]/"tools"))
import engine_source_chain as chain
import engine_smoke_run as smoke
from engine_source_chain import read, digest, world_fingerprint


class Boundary(Exception):
    pass


def main():
    if not __debug__:
        raise RuntimeError("Enable assertions")
    spec = read(D/"S6_V01_LAUNCH_R13_2026_12_16.json")
    row = chain.stages(chain.GPU)[0][0]
    source = row["preserved_historical_candidate"]["source_save"]
    result = chain.admit(row,source,spec["world"])
    real_fingerprint = world_fingerprint
    for fault in ("world","pack","pose"):
        def altered(path):
            if path.name == spec["pack"] and fault == "pack":
                return "changed"
            return real_fingerprint(path)
        case = dict(row,pose=dict(row["pose"],yaw=0)) if fault=="pose" else row
        with patch.object(chain,"world_fingerprint",altered):
            try:
                chain.admit(case,source,"changed" if fault=="world" else spec["world"])
            except ValueError as exc:
                assert str(exc) == {"world":"cave identity","pack":"RGB pack","pose":"initial cave pose"}[fault]
            else:
                raise AssertionError(fault)
    root = Path(spec["artifacts"])/uuid.uuid4().hex
    root.mkdir()
    folder = root/"edit"
    actions = root/"actions.json"
    actions.write_text(json.dumps(row["route"]["world_actions"]))
    cmd = chain.command(chain.GPU,row,source,folder,actions,row["functional_timeout_seconds"])
    runtime = chain.ROOT/"bin"
    config = digest(runtime/"config.json")
    original = smoke.subprocess.Popen

    def stop(argv, *args, **kwargs):
        if argv[0] == "git":
            return original(argv,*args,**kwargs)
        assert Path(argv[1]) == chain.ROOT/"tools/flight_sim_run.py", argv
        route = read(folder/"route.json")
        bot = read(folder/"bot-route.json")
        name = route["fixture_world"]
        assert name != source and name == argv[argv.index("--world")+1] == bot["isolated_world"]
        assert "--strict-no-relocation" in argv and "--require-existing-world" in argv
        assert route["command"] == argv and route["world_seed"] == row["seed"]
        assert route["source_world_sha256"] == route["prepared_world_sha256"] == spec["world"]
        assert world_fingerprint(runtime/"worlds"/name) == spec["world"]
        assert bot["world_actions"] == row["route"]["world_actions"]
        assert bot["waypoints"] == row["route"]["waypoints"] and bot["relative"]
        result.update(route=str(folder/"route.json"), route_hash=digest(folder/"route.json"),
                      bot_hash=digest(folder/"bot-route.json"), fixture=name)
        raise Boundary

    with patch.object(sys,"argv",cmd[2:]), patch.object(smoke.subprocess,"Popen",stop):
        try:
            smoke.main()
        except Boundary:
            pass
        else:
            raise AssertionError("child boundary missing")
    assert digest(runtime/"config.json") == config
    assert world_fingerprint(runtime/"worlds"/source) == spec["world"]
    print(json.dumps(result))


if __name__ == "__main__":
    main()
