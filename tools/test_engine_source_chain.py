import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import engine_smoke_run as smoke
import engine_source_chain as chain


def write(path, data):
    path.write_text(json.dumps(data))


class ChainTest(unittest.TestCase):
    def test_parser(self):
        for profile in (chain.GPU,chain.CPU):
            rows, total = chain.stages(profile)
            self.assertEqual(total, 900 if profile == chain.CPU else None)
            for row in rows:
                with tempfile.TemporaryDirectory() as tmp:
                    actions = Path(tmp)/"actions.json"
                    write(actions,row["route"]["world_actions"])
                    cmd = chain.command(profile,row,"world",tmp,actions,900)
                    with patch.object(sys,"argv",cmd[2:]), patch.object(smoke,"run",return_value={"status":"PASS"}) as run:
                        self.assertEqual(smoke.main(),0)
                        args = run.call_args.kwargs
                        self.assertEqual(args["force_cpu_backends"],profile == chain.CPU)
                        self.assertEqual(args["world_actions"],row["route"]["world_actions"])
                        self.assertTrue(args["normal_shutdown"] and args["exact_action_save"])
                        self.assertEqual(args["round_trip"],row["route"]["mode"]=="round_trip")
                        self.assertEqual(args["startup_only"],not args["round_trip"])
        with self.assertRaises(ValueError):
            chain.stages("gles-full")

    def simulate(self, fault=None):
        rows, _ = chain.stages(chain.GPU)
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        worlds = root/"bin/worlds"
        first = "EngineSmoke_"+"0"*32
        (worlds/first).mkdir(parents=True)
        write(worlds/first/"users.json",{"Username":rows[0]["pose"]})
        write(worlds/first/"world_data.json",{})
        names = [first]

        def launch(cmd, **kwargs):
            def value(flag):
                return cmd[cmd.index(flag)+1]
            self.assertEqual(value("--world"),names[-1])
            row = rows[len(names)-1]
            folder = Path(value("--artifacts"))
            folder.mkdir()
            source = chain.world_fingerprint(worlds/names[-1])
            name = "EngineSmoke_"+str(len(names))*32
            names.append(name)
            (worlds/name).mkdir()
            write(worlds/name/"world_data.json",{"stage":len(names)})
            plan = chain.read(Path(value("--world-actions")))
            if fault == "actions":
                plan["entries"].clear()
            write(folder/"bot-route.json",dict(world_actions=plan,isolated_world=name,
                  waypoints=row["route"]["waypoints"]))
            write(folder/"route.json",dict(fixture_world=name,world_seed=row["seed"],
                  source_world_sha256="wrong" if fault=="source" else source,
                  prepared_world_sha256=source,round_trip="--round-trip" in cmd,
                  startup_only="--startup-only" in cmd,bot_route_sha256=chain.digest(folder/"bot-route.json")))
            components = {k:dict(status="FAIL" if fault==k else "PASS")
                          for k in ("world_actions","normal_shutdown")}
            write(folder/"smoke-verdict.json",dict(status="PASS",components=components))
            write(folder/"world-actions-evidence.json",components["world_actions"])

        with patch.object(chain,"admit"), patch.object(chain,"ROOT",root), patch.object(chain,"stages",return_value=(rows,None)), patch.object(chain.subprocess,"run",launch):
            result = chain.execute(chain.GPU, first, chain.world_fingerprint(worlds/first), root/"out")
            self.assertEqual(len(names),5)
            self.assertEqual(result,(names[-1],chain.world_fingerprint(worlds/names[-1])))

    def test_material_gate(self):
        for trip in (True,False):
            required=["runtime","startup","normal_shutdown","build_provenance","world_actions"]
            required+=["route","inspection","route_path"] if trip else ["observation"]
            states={k:dict(status="PASS") for k in required}
            states["performance"]=dict(status="UNTESTED")
            verdict=dict(status="UNTESTED",components=states)
            chain.material_gate(verdict,trip,2)
            for key in required+["performance","unexpected"]:
                with self.subTest(key=key), self.assertRaises(ValueError):
                    chain.material_gate(dict(verdict,components=dict(states,**{
                        key:dict(status="FAIL" if key=="performance" else "UNTESTED")})),trip,2)
            for code in (0,1,124):
                with self.assertRaises(ValueError):
                    chain.material_gate(verdict,trip,code)

    def test_handoff(self):
        self.simulate()

    def test_rejections(self):
        for fault in ("source","actions","world_actions","normal_shutdown"):
            with self.subTest(fault=fault), self.assertRaises(ValueError):
                self.simulate(fault)


if __name__ == "__main__":
    unittest.main()
