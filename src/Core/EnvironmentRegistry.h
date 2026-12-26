#pragma once

#include <string>
#include <string_view>

namespace cutum::environment
{
// Trace collects observations. Behavior changes normal execution. QA can
// drive game actions. GuardOverride identifies switches that bypass safety
// checks. These labels describe the current readers and do not enable them.
enum class Kind { Trace, Behavior, QA, GuardOverride, Unregistered };

struct Variable
{
  std::string_view name;
  Kind kind;
};

// The trailing counts pin legacy direct getenv calls for the source lint.
// New entries have zero direct calls and use the shared environment helpers.
inline constexpr Variable Registry[] = {
    // Trace
    {"CUBATARIUM_ASYNC_RELIGHT_STORAGE_DIAGNOSTICS", Kind::Trace}, // reads=0
    {"CUBATARIUM_AUDIO_QA", Kind::QA}, // reads=1
    {"CUBATARIUM_COLUMN_FRAME_TRACE", Kind::Trace}, // reads=1
    {"CUBATARIUM_COLUMN_HISTORY_DIAGNOSTICS", Kind::Trace}, // reads=0
    {"CUBATARIUM_GIT_SHA", Kind::Trace}, // reads=1
    {"CUBATARIUM_LOG_DIR", Kind::Trace}, // reads=2
    {"CUBATARIUM_MESH_OWNER_TRACE", Kind::Trace}, // reads=0
    {"CUBATARIUM_PERF_LOG", Kind::Trace}, // reads=1
    {"CUBATARIUM_PHYSICS_TIMING", Kind::Trace}, // reads=0
    {"CUBATARIUM_RELIGHT_AUDIT", Kind::Trace}, // reads=1
    {"CUBATARIUM_RELIGHT_CENSUS", Kind::Trace}, // reads=0
    {"CUBATARIUM_RELIGHT_STORAGE_DIAGNOSTICS", Kind::Trace}, // reads=0
    {"CUBATARIUM_RELIGHT_WATCHDOG", Kind::Trace}, // reads=0
    {"CUBATARIUM_VISIBILITY_AUDIT", Kind::Trace}, // reads=1
    {"CUBATARIUM_WORLDGEN_SEAL_AUDIT", Kind::Trace}, // reads=1
    {"CUBATARIUM_WORLD_MEMORY_PHASES", Kind::Trace}, // reads=0
    {"CUBA_CATALOG_QUEUE_ROOTS", Kind::Trace}, // reads=1
    {"CUBA_CATALOG_ROOT_SOURCE", Kind::Trace}, // reads=4
    {"CUBA_CATALOG_RUNTIME_DOMAIN", Kind::Trace}, // reads=4
    {"CUBA_CATALOG_VISUAL_PHASES", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE_BUFFERED", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE_FILE", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE_SECONDARY", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE_SECONDARY_FILE", Kind::Trace}, // reads=1
    {"CUBA_CHUNK_RESIDENCY_TRACE_START_COLUMN", Kind::Trace}, // reads=1
    {"CUBA_CREATURE_PASS_TIMING_PATH", Kind::Trace}, // reads=1
    {"CUBA_DISK_READ_FAILURE_ARTIFACTS", Kind::Trace}, // reads=1
    {"CUBA_FLIGHT_FRAME_TIMINGS", Kind::Trace}, // reads=1
    {"CUBA_FLIGHT_PERIODIC_RECEIPTS", Kind::Trace}, // reads=1
    {"CUBA_FLIGHT_QHD_REPORT", Kind::Trace}, // reads=3
    {"CUBA_FLIGHT_ROUTE_REPORT", Kind::Trace}, // reads=1
    {"CUBA_FLIGHT_TELEMETRY", Kind::Trace}, // reads=1
    {"CUBA_FLUID_RENDER_MAX_X", Kind::Trace}, // reads=0
    {"CUBA_FLUID_RENDER_MIN_X", Kind::Trace}, // reads=0
    {"CUBA_FLUID_RENDER_TRACE", Kind::Trace}, // reads=0
    {"CUBA_FOCUS_SLICE_TRACE_PER_STATE", Kind::Trace}, // reads=1
    {"CUBA_GL_DEBUG", Kind::Trace}, // reads=1
    {"CUBA_GPU_PASS_TIMING", Kind::Trace}, // reads=1
    {"CUBA_GPU_PROCESS_PROFILE", Kind::Trace}, // reads=1
    {"CUBA_GPU_PROCESS_PROFILE_PATH", Kind::Trace}, // reads=1
    {"CUBA_ICON_TIMING", Kind::Trace}, // reads=1
    {"CUBA_LIGHT_FLICKER_TRACE", Kind::Trace}, // reads=1
    {"CUBA_MESH_APPLY_PROFILE", Kind::Trace}, // reads=1
    {"CUBA_MESH_APPLY_PROFILE_PATH", Kind::Trace}, // reads=1
    {"CUBA_MESH_AUDIT_AFTER_SEC", Kind::Trace}, // reads=0
    {"CUBA_MISS_FRAME_TRACE", Kind::Trace}, // reads=1
    {"CUBA_MODERN_ITEM_FIELD_OBSERVE", Kind::Trace}, // reads=2
    {"CUBA_QA_JUMPLOG", Kind::Trace}, // reads=1
    {"CUBA_QA_SPAWNLOG", Kind::Trace}, // reads=4
    {"CUBA_QA_TICKDUMP", Kind::Trace}, // reads=1
    {"CUBA_QA_TICKDUMP_FRAMES", Kind::Trace}, // reads=1
    {"CUBA_QA_TICKDUMP_ID", Kind::Trace}, // reads=1
    {"CUBA_QHD_FRAGMENT_LOG", Kind::Trace}, // reads=4
    {"CUBA_QHD_OWNER_LOG", Kind::Trace}, // reads=3
    {"CUBA_QHD_RAY_LIGHT", Kind::Trace}, // reads=1
    {"CUBA_REGISTERED_STACK_CHECKPOINTS", Kind::Trace}, // reads=0
    {"CUBA_SAMPLE_CALLERS_OF", Kind::Trace}, // reads=1
    {"CUBA_SAMPLE_PROFILE", Kind::Trace}, // reads=1
    {"CUBA_SAMPLE_PROFILE_ALL_THREADS", Kind::Trace}, // reads=1
    {"CUBA_SAMPLE_PROFILE_DELAY_SEC", Kind::Trace}, // reads=1
    {"CUBA_SAMPLE_PROFILE_DUMP_AT_SEC", Kind::Trace}, // reads=1
    {"CUBA_SAMPLE_PROFILE_INTERVAL_MS", Kind::Trace}, // reads=1
    {"CUBA_STAGE_WATCHDOG_INTERVAL_MS", Kind::Trace}, // reads=0
    {"CUBA_STAGE_WATCHDOG_PATH", Kind::Trace}, // reads=1
    {"CUBA_STAGE_WATCHDOG_THRESHOLD_MS", Kind::Trace}, // reads=0
    {"CUBA_STALL_TRACE", Kind::Trace}, // reads=1
    {"CUBA_STARTUP_PROGRESS", Kind::Trace}, // reads=1
    {"CUBA_STREAMER_UNLOAD_TRACE", Kind::Trace}, // reads=2
    {"CUBA_STREAMING_DETAIL_TRACE", Kind::Trace}, // reads=4
    {"CUBA_SURFACE_LIGHT_DIAGNOSTICS", Kind::Trace}, // reads=1
    {"CUBA_TRACE_CHUNK", Kind::Trace}, // reads=6
    {"CUBA_TRACE_CHUNK_LIGHT_PROOF", Kind::Trace}, // reads=0
    {"CUBA_TRACE_DIRTY_OWNER", Kind::Trace}, // reads=1
    {"CUBA_TRACE_LIT_TO_DARK", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_CENTER_EVERY_FRAME", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_CPU_ONLY", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_DENSE_PIXELS", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_FOCUS_PROBES", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_GPU_RANGE_WITNESS", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_PIXEL_MAX_X", Kind::Trace}, // reads=0
    {"CUBA_VISUAL_BLACK_TRACE_PIXEL_MIN_X", Kind::Trace}, // reads=0
    {"CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_SCREEN_RAY", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_PIXEL_ON_STALLED_CENSUS", Kind::Trace}, // reads=1
    {"CUBA_VISUAL_BLACK_TRACE_PIXEL_PROBE_STRIDE", Kind::Trace}, // reads=0
    {"CUBA_VISUAL_BLACK_TRACE_WATER_LAYER", Kind::Trace}, // reads=0
    {"CUBA_WATER_FACE_SCAN", Kind::Trace}, // reads=0
    {"CUBA_WEST_TRANSPARENT_PACKET_PATH", Kind::Trace}, // reads=2
    {"CUBA_WEST_WET_PACKET_PATH", Kind::Trace}, // reads=3
    {"CUBA_WEST_WET_PACKET_WORLD", Kind::Trace}, // reads=4
    {"CUBA_WEST_WET_POLYGON_MODE_WITNESS", Kind::Trace}, // reads=1
    {"CUBA_WEST_WET_PROGRESS_PATH", Kind::Trace}, // reads=1
    {"CUBA_WEST_WET_PROJECTION_WITNESS", Kind::Trace}, // reads=2
    {"CUBA_WORLD_COLUMN_SAVE_TRACE", Kind::Trace}, // reads=1
    {"CUBA_WORLD_COLUMN_SOURCE_TRACE", Kind::Trace}, // reads=4
    // Behavior
    {"CUBATARIUM_ANDROID_GPU", Kind::Behavior}, // reads=2
    {"CUBATARIUM_FORCE_CPU", Kind::Behavior}, // reads=3
    {"CUBATARIUM_GPU_BLOCKLIGHT_COMPUTE", Kind::Behavior}, // reads=1
    {"CUBATARIUM_GPU_CULL_MODE", Kind::Behavior}, // reads=1
    {"CUBATARIUM_GPU_MASK_READBACK", Kind::Behavior}, // reads=1
    {"CUBATARIUM_GPU_OPAQUE_SORT", Kind::Behavior}, // reads=2
    {"CUBATARIUM_MESH_DRAIN_PREPARATION", Kind::Behavior}, // reads=0
    {"CUBATARIUM_POOL_SYNC", Kind::Behavior}, // reads=1
    {"CUBATARIUM_PREFER_GPU_STORE_PATCH", Kind::Behavior}, // reads=1
    {"CUBA_CREATURE_LABELS", Kind::Behavior}, // reads=1
    {"CUBA_CREATURE_LOCAL_LIGHT", Kind::Behavior}, // reads=1
    {"CUBA_DEMAND_CUTOVER", Kind::Behavior}, // reads=1
    {"CUBA_DEMAND_SHADOW", Kind::Behavior}, // reads=1
    {"CUBA_DISABLE_GREEDY_SURFACE_RESOLVER", Kind::Behavior}, // reads=1
    {"CUBA_FIXED_TIME", Kind::Behavior}, // reads=1
    {"CUBA_FULL_TRANSPARENT_FIELD", Kind::Behavior}, // reads=2
    {"CUBA_KICK_UNFINISHED", Kind::Behavior}, // reads=2
    {"CUBA_NO_PREVIEW_FADE", Kind::Behavior}, // reads=1
    {"CUBA_PACK_REAPPLY", Kind::Behavior}, // reads=1
    {"CUBA_RELIGHT_REPLACE_OWNER", Kind::Behavior}, // reads=0
    {"CUBA_SCHEDULE_SHED_UV1", Kind::Behavior}, // reads=0
    {"CUBA_STREAM_SIMPLE", Kind::Behavior}, // reads=0
    {"CUBA_VISUAL_OBLIGATION_CUTOVER", Kind::Behavior}, // reads=1
    {"CUBA_VISUAL_OBLIGATION_SHADOW", Kind::Behavior}, // reads=1
    // QA
    {"CUBA_CREATURE_LIGHT_BENCH", Kind::QA}, // reads=1
    {"CUBA_CREATURE_QA_FOOT_PROBE_PATH", Kind::QA}, // reads=1
    {"CUBA_CREATURE_QA_MODELS", Kind::QA}, // reads=3
    {"CUBA_DEBUG_FLUID_FRAGMENT_MARKER", Kind::QA}, // reads=0
    {"CUBA_DEBUG_MARK_TRANSPARENT_FRAGMENTS", Kind::QA}, // reads=1
    {"CUBA_DEBUG_NO_UNDERWATER_FOG", Kind::QA}, // reads=1
    {"CUBA_DEBUG_PRUNE", Kind::QA}, // reads=1
    {"CUBA_DEBUG_TRANSPARENT_SINGLE_PASS", Kind::QA}, // reads=1
    {"CUBA_DISK_AIR_CANCEL_PROBE", Kind::QA}, // reads=1
    {"CUBA_DISK_READ_FAILURE_PROBE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_AIR_POCKET_PROBE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_BENCH_OVERLAY", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_BREAK_BLOCK", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_BREAK_EYE", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_CAPTURE_DELAY_SEC", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_CAPTURE_DIR", Kind::QA}, // reads=5
    {"CUBA_FLIGHT_CAPTURE_ENCODE_DELAY_MS", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_CAPTURE_FRONT_AFTER_SWAP", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_CAPTURE_INTERVAL_SEC", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_CAPTURE_MAX_X", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_CAPTURE_MIN_X", Kind::QA}, // reads=0
    {"CUBA_FLIGHT_FIND_WATER", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_MOVE_SPEED_SCALE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_ALL", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_BEHAVIOR", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_CLOSE", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_ENVELOPE_PROFILE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_ENVELOPE_VARIANT", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_EQUIPMENT_MATERIAL", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_EQUIPMENT_MATRIX", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_EXPOSE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_EXTEND_MENU_CYCLES", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FACE_REPAIR_ONLY", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FAST_GENERATION_EXIT", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FAST_GENERATION_EXIT_RUN_ID", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FEED", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FIRST_PAINT_DEBT", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FLOW_ONLY", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FLUID_TRANSITIONS", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FOLLOW", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FOLLOW_SITTING", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FP_ITEM", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_FP_MATRIX", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_FP_SKIN", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_GENERATION_SHUTDOWN", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_GRID", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_QA_GROW", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_HOLD", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_KILL", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_LAVA", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_QA_MATRIX", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_MELEE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_MENU_CYCLES", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_QA_MOUNT_SUPPORT", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PET_ORDER", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PICK", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_POSED_CULLING", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PREVIEWS", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PREVIEW_SPECIES", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PRIMARY_STATE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_PROGRESS", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_QA_RECORD_WRITERS", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_RECORD_WRITER_CASE", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_RESET", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_RESOURCE_CACHE_PROBE", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_RESOURCE_RELOAD_PROBE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_RIDE", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_RIDE_SPECIES", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_SAVE_AT", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_SAVE_PROBE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_SCARE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_SKIN", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_SPECIES", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_TAME", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_TERRAIN_SAVE", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_TERRAIN_SAVE_VARIANT", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_TRANSITION_PROBE", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_VIEWSPAWN", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WALK", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WATER", Kind::QA}, // reads=3
    {"CUBA_FLIGHT_QA_WORLD_GEAR", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WORLD_MOTION", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WORLD_MOTION_LOG", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WORLD_MOVE_SPEED", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_QA_WORLD_USER", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_QA_YAW_SWEEP", Kind::QA}, // reads=1
    {"CUBA_FLIGHT_STEADY_VIEWS", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_WARM", Kind::QA}, // reads=2
    {"CUBA_FLIGHT_WATER_UNDER", Kind::QA}, // reads=1
    {"CUBA_HUMAN_MOTION_QA", Kind::QA}, // reads=1
    {"CUBA_INVENTORY_ICONS_QA", Kind::QA}, // reads=1
    {"CUBA_ITEMS_CARRY_VISUAL_QA", Kind::QA}, // reads=1
    {"CUBA_ITEMS_INVENTORY_QA", Kind::QA}, // reads=2
    {"CUBA_ITEMS_SURVIVAL_LOOP_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_FIELD_CONSUMER_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_LAB_ART_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_LAB_DISPLAY_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_LAB_PREVIEW_GPU_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_LAB_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_PERF_FP_TIMING", Kind::QA}, // reads=1
    {"CUBA_ITEM_PERF_MEASURE_SECONDS", Kind::QA}, // reads=1
    {"CUBA_ITEM_PERF_QA", Kind::QA}, // reads=2
    {"CUBA_ITEM_PERF_SCENE", Kind::QA}, // reads=1
    {"CUBA_ITEM_PRESENTATION_IDS", Kind::QA}, // reads=1
    {"CUBA_ITEM_PRESENTATION_QA", Kind::QA}, // reads=1
    {"CUBA_ITEM_WORLD_VISUAL_QA", Kind::QA}, // reads=1
    {"CUBA_OWNERSHIP_CATALOG_VISUAL_QA", Kind::QA}, // reads=2
    {"CUBA_PALETTE_GRID_QA", Kind::QA}, // reads=1
    {"CUBA_PLAYER_APPEARANCE_QA", Kind::QA}, // reads=1
    {"CUBA_PLAYER_APPEARANCE_UI_QA", Kind::QA}, // reads=1
    {"CUBA_PLAYER_WINDOW_QA", Kind::QA}, // reads=1
    {"CUBA_QA_DESPAWN_RADIUS", Kind::QA}, // reads=1
    {"CUBA_QA_SATIETY", Kind::QA}, // reads=1
    {"CUBA_QHD_OPTICS_ANIMATION", Kind::QA}, // reads=1
    {"CUBA_QHD_OPTICS_CAMERA_STEP", Kind::QA}, // reads=1
    {"CUBA_RGB_REFERENCE", Kind::QA}, // reads=2
    {"CUBA_TEST_FORCE_GLOBAL_MESH_CANCEL", Kind::QA}, // reads=1
    {"CUBA_TEST_TIME_MESH_MATERIALS", Kind::QA}, // reads=2
    {"CUBA_TEST_TIME_NO_SURFACE", Kind::QA}, // reads=2
    // GuardOverride
    {"CUBA_DEBUG_DISABLE_OPAQUE_DEPTH_GUARD", Kind::GuardOverride}, // reads=1
    {"CUBA_NO_RECONCILE", Kind::GuardOverride}, // reads=1
    {"CUBA_NO_REPAIR_GUARD", Kind::GuardOverride}, // reads=2
    {"CUBA_PREVIEW_OLD_POLICY", Kind::GuardOverride}, // reads=1
};

inline const char *Label(Kind kind)
{
  switch (kind)
  {
  case Kind::Trace: return "trace";
  case Kind::Behavior: return "behavior";
  case Kind::QA: return "qa";
  case Kind::GuardOverride: return "guard-override";
  default: return "unregistered";
  }
}

// Read only the key. Even paths and unknown values can contain private data.
// Windows environment keys are case insensitive, POSIX names are not.
template <class Char, class Report>
void Inspect(const Char *entry, bool ignore_case, Report report)
{
  if (!entry || !*entry || *entry == '=')
    return;
  const auto upper = [ignore_case](Char c)
  {
    return ignore_case && c >= 'a' && c <= 'z' ? static_cast<Char>(c - 'a' + 'A') : c;
  };
  for (const char expected : std::string_view("CUBA"))
    if (upper(*entry++) != expected)
      return;
  std::string name = "CUBA";
  for (; *entry && *entry != '='; ++entry)
  {
    const auto c = upper(*entry);
    name += (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' ? static_cast<char>(c) : '?';
  }
  if (*entry != '=' || (name.compare(0, 5, "CUBA_") && name.compare(0, 11, "CUBATARIUM_")))
    return;
  for (const auto &variable : Registry)
    if (variable.name == name)
    {
      report(name, variable.kind);
      return;
    }
  report(name, Kind::Unregistered);
}
} // namespace cutum::environment
