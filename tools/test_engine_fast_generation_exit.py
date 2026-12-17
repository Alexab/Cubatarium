import copy
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from engine_fast_generation_exit import validate_witness, verify_documents, verify_artifacts

# Fixed primitive profile from the sealed, prereg-referenced W83 Full route;
# no actual new native result or current process is used to author this input.
WORLD_PROFILE = json.loads(r'''{"async_chunk_generation":true,"async_chunk_io":true,"async_relight":true,"bedrock_top_y":-64,"cave_params":{"chunk_gate_threshold":0.25,"density_cave_amplitude":0.15000000596046448,"max_depth_below_surface":48,"min_depth_below_surface":2,"min_y":-60,"scale":0.03999999910593033,"style":"noise","threshold":0.6399999856948853,"use_density_field":true},"caves":true,"decoration":true,"fill_fire":false,"fill_lava":true,"fill_water":true,"flat_surface_y":3,"generator":"overworld","ground_cover":true,"max_chunk_commits_per_frame":3,"max_chunk_commits_per_frame_boost":6,"max_height":319,"max_load_ops_per_frame":4,"max_load_ops_per_frame_boost":8,"max_unload_ops_per_frame":2,"min_height":-64,"movement_prefetch_threshold":1.5,"movement_speed_boost_threshold":2.0,"ores":true,"preset":"balanced","ravines":{"aquatic_max_depth":5,"enabled":true,"feather_mode":"smoothstep","fill_water":false,"max_depth":40,"min_depth":8,"rarity":600},"relight_thread_count":4,"ring_gate_enabled":false,"sea_level":63,"structures":true,"terrain_backend":"density_3d","trees":true,"tuning":{"biome_blend_radius":14.0,"biome_cold_steppe_weight":1.0,"biome_desert_weight":1.0,"biome_foothills_weight":1.0,"biome_forest_weight":1.0,"biome_hills_weight":1.0,"biome_plains_weight":1.0,"biome_savanna_weight":1.0,"biome_scrubland_weight":1.0,"biome_tundra_weight":1.0,"decoration_density":0.550000011920929,"erosion_strength":0.25,"height_smoothing":true,"height_smoothing_radius":2,"jitter_amplitude":1.0,"ore_density":1.0,"river_width":1.0,"structure_density":0.3499999940395355,"terrain_erosion":0.3199999928474426,"terrain_roughness":0.6000000238418579,"use_analytic_valleys":true,"use_density_refine_parity":true,"use_mudflow_erosion":false,"use_unified_height_field":false,"vegetation_density":0.75},"worldgen_pack_id":"default","worldgen_profile_version":3}''')


def sample():
    witness = {"schema": "fast-generation-exit.v1", "status": "PASS", "phase": "before_fast_process_exit",
               "pid": 101, "world": "EngineSmoke_authored_clone", "run_id": "11111111-1111-4111-8111-111111111111",
               "flight_run_id": "EngineSmoke_authored_clone_20261130T120000", "frame_count": 42, "exit_code": 0,
               "before": {"scheduler": 1000, "populator": 2000, "control": 3000, "buffer_budget": 4000,
                          "result_slots": 5000, "worker_thread_id": 102, "worker_threads": 4, "pool_active": 1,
                          "pool_pending": 0, "queued_count": 1, "completed_count": 0, "active_coord": [2, 0, 3],
                          "queued_coord": [4, 0, 5], "active_token": 11, "queued_token": 12,
                          "gate_waiting": True, "active_token_current": True, "queued_token_current": True},
               "last_in_process": {"scheduler": 1000, "populator": 2000, "control": 3000, "buffer_budget": 4000,
                                   "result_slots": 5000, "worker_thread_id": 102, "worker_threads": 0, "pool_active": 1,
                                   "pool_pending": 0, "queued_count": 0, "completed_count": 0, "gate_waiting": True,
                                   "active_token_current": False, "queued_token_current": False, "busy_detach": True,
                                   "stream_scheduler_cleared": True, "stream_populator_cleared": True,
                                   "owners_retained": True, "active_published": False, "queued_published": False}}
    exe = b"authored retained Release executable fixture"
    exe_sha = hashlib.sha256(exe).hexdigest()
    files = {"src/authored.cpp": "1"*64, "tools/authored.py": "2"*64}
    source_sha = hashlib.sha256(json.dumps(files,sort_keys=True,separators=(",",":")).encode()).hexdigest()
    record = {"schema": "engine-release-build.v1", "config": "Release",
              "command": ["cmake", "--build", "build/desktop-msvc", "--config", "Release", "--target", "Cubatarium", "--parallel", "8"],
              "source": {"sha256": source_sha, "files": files,
                         "coverage": ["src", "cmake", "shaders", "tools", "CMakeLists.txt", "CMakePresets.json", "vcpkg.json", "vcpkg-configuration.json"]},
              "git_sha": "3"*40, "exe_sha256": exe_sha}
    record_bytes = (json.dumps(record,indent=2)+"\n").encode()
    route = {"schema": "engine-smoke-route.v1", "world_source": "World_261", "world_seed": 3940561794,
             "world_profile": copy.deepcopy(WORLD_PROFILE), "fixture_world": witness["world"],
             "source_world_sha256": "820e89c6c84294655a4f38b0abdc009439799e81edbe8d629c2c11fbfe3fee75",
             "config_sha256": "b6cfe0701bcf00c2433cc0aaad85951fbe588abd24949fe59761d0369962fd93",
             "exe_sha256": exe_sha,
             "build_provenance": {"status": "PASS", "record_sha256": hashlib.sha256(record_bytes).hexdigest(), "record": copy.deepcopy(record)},
             "startup_only": True, "normal_shutdown": False, "probe_generation_shutdown": False, "probe_fast_generation_exit": True,
             "fast_generation_exit_run_id": witness["run_id"],
             "command": ["python.exe", "tools/flight_sim_run.py", "--world", witness["world"], "--strict-no-relocation", "--artifact-root", "C:/authored/case"],
             "diagnostic_environment": {"CUBA_FLIGHT_QA_FAST_GENERATION_EXIT": "C:/authored/case/fast-generation-exit.json",
                                        "CUBA_FLIGHT_QA_FAST_GENERATION_EXIT_RUN_ID": witness["run_id"]}}
    parent = {"process_pid": 101, "process_rc": 0, "hang_killed": False, "teleport_cruise": False,
              "run_manifest": {"schema": "a21_run_manifest.v1", "run_id": "different-A21-ID-namespace",
                               "world": witness["world"], "world_seed_or_hash": 3940561794, "exe_hash": exe_sha,
                               "build_flags": {"config": "Release"}}}
    app = {"exit_code": 0, "ingame_frames": 42, "world": witness["world"], "loading_seen": True,
           "teleport_cruise": False, "diagnostic_relocations_after_start": 0, "strict_no_relocation": True,
           "manifest": {"git_sha": "4"*40, "build_type": "Release", "route": "flight-sim", "frame_count": 42,
                        "teleport_cruise": False, "run_id": witness["flight_run_id"]}}
    return {"witness": witness, "route": route, "parent": parent, "app": app, "record": record,
            "record_bytes": record_bytes, "exe_sha": exe_sha, "exe_bytes": exe}


def check(case):
    return verify_documents(case["witness"],case["route"],case["parent"],case["app"],case["record"],case["record_bytes"],case["exe_sha"])


def refresh_record(case):
    case["record_bytes"] = (json.dumps(case["record"],indent=2)+"\n").encode()
    case["route"]["build_provenance"]["record"] = copy.deepcopy(case["record"])
    case["route"]["build_provenance"]["record_sha256"] = hashlib.sha256(case["record_bytes"]).hexdigest()


def write_case(directory, case):
    for name, key in [("route.json","route"),("legacy-gates.json","parent"),("flight_sim_report.json","app"),("fast-generation-exit.json","witness")]:
        (directory/name).write_text(json.dumps(case[key],indent=2)+"\n",encoding="utf-8")
    (directory/"release-provenance.json").write_bytes(case["record_bytes"])
    (directory/"verified-Cubatarium.exe").write_bytes(case["exe_bytes"])


class FastGenerationExitTest(unittest.TestCase):
    def test_busy_worker_cancel_detach_and_parent_terminal_join(self):
        result = check(sample())
        self.assertEqual(result["status"], "PASS")
        self.assertEqual(result["scope_status"], "SCOPED_BUSY_GENERATION_FAST_PROCESS_EXIT")
        self.assertEqual(result["pid"], 101)
        self.assertTrue(result["actual_busy_detach_observed"])
        self.assertTrue(result["worker_still_busy_at_last_in_process_observation"])
        self.assertTrue(result["same_busy_owners_retained_through_last_checkpoint"])
        for key in ("normal_teardown_proven","detached_owner_memory_freed_claimed","process_bytes_or_high_water_composition_claimed",
                    "parent_legacy_performance_gates_replaced","current_worktree_consulted_for_retrospective_identity","full_S0_S6_complete"):
            self.assertFalse(result[key])

    def test_idle_or_missing_live_and_queued_prefix_is_not_this_case(self):
        for key, value in (("pool_active",0),("worker_threads",0),("queued_count",0),("pool_pending",1),
                           ("completed_count",1),("gate_waiting",False),("active_token_current",False),("queued_token_current",False)):
            d=sample();d["witness"]["before"][key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):check(d)

    def test_distinct_typed_owner_and_request_identity_is_required(self):
        for target in ("owner_alias","owner_zero","same_coord","same_token","worker_zero"):
            d=sample();b=d["witness"]["before"]
            if target=="owner_alias":b["populator"]=b["scheduler"]
            elif target=="owner_zero":b["control"]=0
            elif target=="same_coord":b["queued_coord"]=b["active_coord"]
            elif target=="same_token":b["queued_token"]=b["active_token"]
            else:b["worker_thread_id"]=0
            with self.subTest(target=target),self.assertRaises(ValueError):check(d)

    def test_every_retained_owner_and_worker_thread_must_match_last_observation(self):
        for key in ("scheduler","populator","control","buffer_budget","result_slots","worker_thread_id"):
            d=sample();d["witness"]["last_in_process"][key]+=1
            with self.subTest(key=key),self.assertRaisesRegex(ValueError,"replaced or lost"):check(d)

    def test_actual_busy_detach_not_idle_join_or_queued_work(self):
        for key,value in (("pool_active",0),("worker_threads",1),("pool_pending",1),("queued_count",1),("completed_count",1)):
            d=sample();d["witness"]["last_in_process"][key]=value
            with self.subTest(key=key),self.assertRaisesRegex(ValueError,"not an actual detach"):check(d)

    def test_gate_cancel_retention_and_no_publication_are_required_at_last_checkpoint(self):
        for key in ("gate_waiting","busy_detach","stream_scheduler_cleared","stream_populator_cleared","owners_retained",
                    "active_token_current","queued_token_current","active_published","queued_published"):
            d=sample();d["witness"]["last_in_process"][key]=not d["witness"]["last_in_process"][key]
            with self.subTest(key=key),self.assertRaisesRegex(ValueError,"busy worker was released"):check(d)

    def test_failed_partial_normal_or_wrong_phase_receipts_fail_closed(self):
        for target in ("partial","status","phase","native_exit","zero_frames"):
            d=sample()
            if target=="partial":d["witness"].pop("last_in_process")
            elif target=="status":d["witness"]["status"]="FAIL"
            elif target=="phase":d["witness"]["phase"]="after_normal_shutdown"
            elif target=="native_exit":d["witness"]["exit_code"]=1
            else:d["witness"]["frame_count"]=0
            with self.subTest(target=target),self.assertRaises(ValueError):check(d)

    def test_swapped_same_shape_receipt_pid_world_nonce_and_native_run_id_fail(self):
        for key,value in (("pid",202),("world","OtherClone"),("run_id","22222222-2222-4222-8222-222222222222"),("flight_run_id","OtherNativeRun")):
            d=sample();d["witness"][key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):check(d)

    def test_native_flight_id_is_separate_from_A21_manifest_id(self):
        d=sample();self.assertNotEqual(d["parent"]["run_manifest"]["run_id"],d["witness"]["flight_run_id"]);check(d)
        d["witness"]["flight_run_id"]=d["parent"]["run_manifest"]["run_id"]
        with self.assertRaisesRegex(ValueError,"native flight manifest"):check(d)

    def test_inherited_world_source_seed_config_and_procedural_profile_are_pinned(self):
        for key,value in (("world_source","OtherWorld"),("world_seed",1),("source_world_sha256","0"*64),("config_sha256","0"*64)):
            d=sample();d["route"][key]=value
            with self.subTest(key=key),self.assertRaisesRegex(ValueError,"inherited"):check(d)
        d=sample();d["route"]["world_profile"]["caves"]=False
        with self.assertRaisesRegex(ValueError,"procedural Full"):check(d)

    def test_actual_fast_flags_native_command_and_environment_nonce_path_match(self):
        for target in ("normal","old_probe","new_probe","startup","command","nonce","path"):
            d=sample()
            if target=="normal":d["route"]["normal_shutdown"]=True
            elif target=="old_probe":d["route"]["probe_generation_shutdown"]=True
            elif target=="new_probe":d["route"]["probe_fast_generation_exit"]=False
            elif target=="startup":d["route"]["startup_only"]=False
            elif target=="command":d["route"]["command"].append("--normal-shutdown")
            elif target=="nonce":d["route"]["diagnostic_environment"]["CUBA_FLIGHT_QA_FAST_GENERATION_EXIT_RUN_ID"]="other"
            else:d["route"]["diagnostic_environment"]["CUBA_FLIGHT_QA_FAST_GENERATION_EXIT"]="C:/other/fast-generation-exit.json"
            with self.subTest(target=target),self.assertRaises(ValueError):check(d)

    def test_parent_actual_pid_exit_and_no_hang_are_mandatory(self):
        for key,value in (("process_pid",202),("process_pid",True),("process_rc",1),("process_rc",False),("hang_killed",True),("teleport_cruise",True)):
            d=sample();d["parent"][key]=value
            with self.subTest(key=key,value=value),self.assertRaisesRegex(ValueError,"parent-observed"):check(d)

    def test_native_startup_world_frames_and_strict_observation_match(self):
        for key,value in (("exit_code",1),("ingame_frames",41),("world","Other"),("loading_seen",False),
                          ("teleport_cruise",True),("diagnostic_relocations_after_start",1),("strict_no_relocation",False)):
            d=sample();d["app"][key]=value
            with self.subTest(key=key),self.assertRaisesRegex(ValueError,"native startup"):check(d)

    def test_retained_canonical_record_bytes_and_source_digest_bind_current_Release(self):
        for target in ("record_hash","embedded_record","source_digest","coverage","release"):
            d=sample()
            if target=="record_hash":d["route"]["build_provenance"]["record_sha256"]="0"*64
            elif target=="embedded_record":d["route"]["build_provenance"]["record"]["git_sha"]="5"*40
            elif target=="source_digest":
                d["record"]["source"]["files"]["src/authored.cpp"]="6"*64;refresh_record(d)
            elif target=="coverage":
                d["record"]["source"]["coverage"]=["src"];refresh_record(d)
            else:d["record"]["config"]="Debug";refresh_record(d)
            with self.subTest(target=target),self.assertRaises(ValueError):check(d)

    def test_executable_identity_bound_across_retained_binary_route_and_parent(self):
        for target in ("retained","route","record","parent"):
            d=sample()
            if target=="retained":d["exe_sha"]="0"*64
            elif target=="route":d["route"]["exe_sha256"]="0"*64
            elif target=="record":d["record"]["exe_sha256"]="0"*64;refresh_record(d)
            else:d["parent"]["run_manifest"]["exe_hash"]="0"*64
            with self.subTest(target=target),self.assertRaises(ValueError):check(d)

    def test_legacy_performance_failure_is_preserved_without_erasing_scoped_terminal(self):
        d=sample();d["parent"]["pass"]=False;d["parent"]["gates"]={"legacy_performance_failed":True}
        self.assertFalse(check(d)["parent_legacy_performance_gates_replaced"])

    def test_files_strict_duplicate_missing_swapped_and_exact_pristine_restoration(self):
        with TemporaryDirectory() as temp:
            directory=Path(temp);d=sample();write_case(directory,d)
            initial={p.name:p.read_bytes() for p in directory.iterdir()}
            positive=verify_artifacts(directory)
            p=directory/"fast-generation-exit.json"
            swapped=copy.deepcopy(d["witness"]);swapped["pid"]+=1;p.write_text(json.dumps(swapped),encoding="utf-8")
            with self.assertRaises(ValueError):verify_artifacts(directory)
            p.write_bytes(initial[p.name]);self.assertEqual(verify_artifacts(directory),positive)
            p.unlink()
            with self.assertRaisesRegex(ValueError,"missing required"):verify_artifacts(directory)
            p.write_bytes(b'{"schema":1,"schema":2}')
            with self.assertRaisesRegex(ValueError,"duplicate JSON field"):verify_artifacts(directory)
            p.write_bytes(initial[p.name])
            self.assertEqual({p.name:p.read_bytes() for p in directory.iterdir()},initial)
            self.assertEqual(verify_artifacts(directory),positive)


if __name__=="__main__":unittest.main()

