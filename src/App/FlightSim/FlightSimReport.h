#ifndef FLIGHT_SIM_REPORT_H
#define FLIGHT_SIM_REPORT_H

#include "World/Core/World.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "World/Mesh/WorldMeshService.h"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace cutum
{

class UApplication;
class UCore;
class UDesktopPlatformWindow;
class UGeometryEngine;
class UTextureCubeStorage;
class UWorld;
struct FlightCaptureGpuCheckpoint;

struct FlightInterval
{
  int frame;
  double wall, time;
  bool forward, stopped;
  glm::vec3 eye;
  double physics, move, block, drain, stream, mesh, render;
  flight_timing::BlockPhases phases;
  int blocked, missing, distance, holes, pending, underfeet, repair_pressure;
  MeshRadiusDiagnostics mesh_radii;
  int64_t steady_us, main_cpu_us;
  int processor;
  double commit_apply, commit_light, io_apply, io_finalize;
  double light_capture, light_apply, light_install, autosave, swap;
  // The visual census can span several frames. Keep the actual refresh
  // counts beside the held values, including pressure from evicted edits.
  int census_calls, census_full, census_incremental, census_hits,
      census_overflow;
  double refresh_unfinished, refresh_pressure, mesh_dirty, mesh_immediate;
};

std::string EscapeFlightReportJson(const std::string &s);

void WriteFlightTimingCsv(const std::filesystem::path &path,
                          const std::vector<FlightInterval> &intervals,
                          int ingame_frames_seen);

void WriteFlightProcessDiagnosticsJson(
    std::ostream &report, const UWorld &world, const UCore &core,
    const UGeometryEngine &geometry_engine, const UApplication &application,
    const UDesktopPlatformWindow &window,
    const std::shared_ptr<UTextureCubeStorage> &texture_cube_instance,
    const FlightCaptureGpuCheckpoint &captureCheckpoint);

} // namespace cutum

#endif
