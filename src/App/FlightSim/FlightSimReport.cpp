#include "App/FlightSim/FlightSimReport.h"
#include "App/Application.h"
#include "App/Core.h"
#include "App/Platform/CatalogRuntimeDomainProbe.h"
#include "App/Platform/DesktopPlatformWindow.h"
#include "App/Platform/FlightCaptureGpuCheckpoint.h"
#include "App/Platform/FlightCaptureStorageReport.h"
#include "Core/Platform/WindowsMemoryCheckpoint.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/RenderImageStorageReport.h"
#include "Render/Engine/TerrainGpuBufferReport.h"
#include "Render/Gl/PersistentComputeStorage.h"
#include "Render/Textures/TextureCube.h"
#include "World/Core/World.h"
#include <fstream>
#include <iostream>
#include <locale>
#include <nlohmann/json.hpp>

namespace cutum
{
std::string EscapeFlightReportJson(const std::string &s)
{

  std::string out;
  out.reserve(s.size() + 8);
  for (const char c : s)
  {
    if (c == '\\' || c == '"')
    {
      out.push_back('\\');
    }
    out.push_back(c);
  }
  return out;
}

void WriteFlightTimingCsv(const std::filesystem::path &path,
                          const std::vector<FlightInterval> &intervals,
                          int ingame_frames_seen)
{
      std::ofstream out(path);
      out.imbue(std::locale::classic());
      out.precision(12);
      out << "frame,wall_ms,time_s,forward,stopped,x,y,z,physics_ms,move_ms,block_ms,"
             "drain_ms,stream_ms,mesh_ms,render_ms,blocks_ms,fluids_ms,relight_ms,"
             "visual_ms,edits,columns,reused,sky_rows,blocked,missing,distance,holes,pending,underfeet";
      for (const auto name : flight_timing::LightOriginNames)
        out << ",light_" << name << "_calls,light_" << name << "_ms";
      out << ",near_mesh_repair_pressure,mesh_effective_rd,mesh_radius_census_valid"
             ",focus_missing_mesh_rd,focus_missing_mesh_rd_plus_one,focus_missing_mesh_unknown"
             ",focus_visual_missing_mesh_rd_n,focus_visual_missing_mesh_rd_plus_one_n"
             ",unfinished_visual_rd_n,unfinished_visual_rd_plus_one_n"
             ",steady_us,main_cpu_us,processor,commit_apply_ms,commit_light_ms"
             ",io_apply_ms,io_finalize_ms,light_capture_ms,light_apply_ms,light_install_ms"
             ",autosave_ms,swap_ms,certificate_inputs_ms,certificate_outputs_ms,certificate_sections,certificate_hash_hits"
             ",census_calls,census_full,census_incremental,census_hits,census_overflow"
             ",refresh_unfinished_ms,refresh_pressure_ms,mesh_dirty_ms,mesh_immediate_ms"
             ",physics_light_over_budget,sky_rows_trimmed,physics_light_capture_ms"
             ",physics_light_compute_ms,physics_light_publish_ms";
      out << '\n';
      for (const auto &f : intervals)
      {
        const auto &p = f.phases;
        out << f.frame << ',' << f.wall << ',' << f.time << ',' << f.forward << ','
            << f.stopped << ',' << f.eye.x << ',' << f.eye.y << ',' << f.eye.z << ','
            << f.physics << ',' << f.move << ',' << f.block << ',' << f.drain << ','
            << f.stream << ',' << f.mesh << ',' << f.render << ',' << p.blocks << ','
            << p.fluids << ',' << p.relight << ',' << p.visual << ',' << p.edits << ','
            << p.columns << ',' << p.reused << ',' << p.sky_rows << ','
            << f.blocked << ',' << f.missing << ','
            << f.distance << ',' << f.holes << ',' << f.pending << ',' << f.underfeet;
        for (const auto &origin : p.light_origins)
          out << ',' << origin.calls << ',' << origin.elapsed;
        const auto &bands = f.mesh_radii;
        out << ',' << f.repair_pressure << ',' << bands.rd << ',' << bands.census_valid
            << ',' << bands.witness_rd << ',' << bands.witness_rd_plus_one
            << ',' << bands.witness_unknown << ',' << bands.missing_rd
            << ',' << bands.missing_rd_plus_one << ',' << bands.unfinished_rd
            << ',' << bands.unfinished_rd_plus_one
            << ',' << f.steady_us << ',' << f.main_cpu_us << ',' << f.processor
            << ',' << f.commit_apply << ',' << f.commit_light << ',' << f.io_apply
            << ',' << f.io_finalize << ',' << f.light_capture << ',' << f.light_apply
            << ',' << f.light_install << ',' << f.autosave << ',' << f.swap
            << ',' << p.certificate_inputs_ms << ',' << p.certificate_outputs_ms
            << ',' << p.certificate_sections
            << ',' << p.certificate_hash_hits
            << ',' << f.census_calls << ',' << f.census_full << ',' << f.census_incremental
            << ',' << f.census_hits << ',' << f.census_overflow
            << ',' << f.refresh_unfinished << ',' << f.refresh_pressure
            << ',' << f.mesh_dirty << ',' << f.mesh_immediate
            << ',' << p.physics_light_over_budget << ',' << p.sky_rows_trimmed
            << ',' << p.physics_light_capture_ms << ',' << p.physics_light_compute_ms
            << ',' << p.physics_light_publish_ms;
        out << '\n';
      }
      out.close();
      if (!out || intervals.size() + 1 != static_cast<size_t>(ingame_frames_seen))
        std::cerr << "flight timing data incomplete\n";
}

void WriteFlightProcessDiagnosticsJson(
    std::ostream &report, const UWorld &world, const UCore &core,
    const UGeometryEngine &geometry_engine, const UApplication &application,
    const UDesktopPlatformWindow &window,
    const std::shared_ptr<UTextureCubeStorage> &texture_cube_instance,
    const FlightCaptureGpuCheckpoint &captureCheckpoint)
{
          report << "  \"native_thread_stacks_after_loop\": " << DescribeNativeThreadStacks().dump() << ",\n";
          TerrainGpuBufferCensus terrainBuffers;
          geometry_engine.InspectTerrainGpuBuffers(terrainBuffers);
          InspectWorldPackedBuffers(world, terrainBuffers);
          report << "  \"terrain_gpu_buffers_after_loop\": "
                 << DescribeTerrainGpuBuffers(terrainBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus guiBuffers;
          application.InspectGuiGpuBuffers(guiBuffers);
          report << "  \"gui_gpu_buffers_after_loop\": "
                 << DescribeGuiGpuBuffers(guiBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus previewBuffers;
          application.InspectPreviewGpuBuffers(previewBuffers);
          report << "  \"preview_gpu_buffers_after_loop\": "
                 << DescribePreviewGpuBuffers(previewBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus iconReadbacks;
          application.InspectIconReadbackGpuBuffers(iconReadbacks);
          report << "  \"icon_readback_gpu_buffers_after_loop\": "
                 << DescribeIconReadbackGpuBuffers(iconReadbacks.Read()).dump() << ",\n";
          TerrainGpuBufferCensus actorBuffers;
          CreatureMeshGpuCache::Instance().InspectGpuBuffers(actorBuffers);
          InspectCreatureBonePaletteGpu(actorBuffers);
          geometry_engine.InspectActorGpuBuffers(actorBuffers);
          application.InspectActorGpuBuffers(actorBuffers);
          report << "  \"actor_gpu_buffers_after_loop\": "
                 << DescribeActorGpuBuffers(actorBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus geometryBuffers;
          geometry_engine.InspectGeometryGpuBuffers(geometryBuffers);
          report << "  \"geometry_gpu_buffers_after_loop\": "
                 << DescribeGeometryGpuBuffers(geometryBuffers.Read()).dump() << ",\n";
          TerrainGpuBufferCensus effectsBuffers;
          geometry_engine.InspectEffectsGpuBuffers(effectsBuffers);
          window.InspectFlightCaptureGpuBuffers(effectsBuffers);
          report << "  \"effects_gpu_buffers_after_loop\": "
                 << DescribeEffectsGpuBuffers(effectsBuffers.Read()).dump() << ",\n";
          report << "  \"window_capture_gpu_lifetime\": " << nlohmann::json{
              {"before_shutdown", DescribeEffectsGpuBuffers(captureCheckpoint.beforeShutdown)},
              {"after_shutdown", DescribeEffectsGpuBuffers(captureCheckpoint.afterShutdown)}}.dump() << ",\n";
          report << "  \"window_capture_cpu_storage\": " << nlohmann::json{
              {"before_shutdown", DescribeFlightCaptureCpuStorage(captureCheckpoint.cpuBeforeShutdown)},
              {"after_shutdown", DescribeFlightCaptureCpuStorage(captureCheckpoint.cpuAfterShutdown)}}.dump() << ",\n";
          TerrainGpuBufferCensus computeBuffers;
          InspectPersistentComputeGpuBuffers(computeBuffers);
          report << "  \"compute_gpu_buffers_after_loop\": "
                 << DescribeComputeGpuBuffers(computeBuffers.Read()).dump() << ",\n";
          report << "  \"selected_gpu_buffers_after_loop\": " << DescribeSelectedGpuBuffers(
              {&terrainBuffers, &guiBuffers, &previewBuffers, &iconReadbacks, &actorBuffers, &geometryBuffers, &effectsBuffers, &computeBuffers}).dump() << ",\n";
          RenderImageCensus renderImages;
          if (texture_cube_instance)
            texture_cube_instance->InspectRenderImages(renderImages);
          if (const auto &textures = core.GetCreatureTextureStorage())
            textures->InspectRenderImages(renderImages);
          geometry_engine.InspectRenderImages(renderImages);
          application.InspectRenderImages(renderImages);
          report << "  \"render_images_after_loop\": " << DescribeRenderImages(renderImages.Read()).dump() << ",\n";
          const auto checkpoint = ReadWindowsMemoryCheckpoint();
          const auto &process = checkpoint.before;
          report << "  \"windows_gpu_memory_after_loop\": " << DescribeWindowsGpuMemory(checkpoint.driver).dump() << ",\n";
          report << "  \"windows_memory_checkpoint_after_loop\": "
                 << DescribeWindowsMemoryCheckpoint(checkpoint).dump() << ",\n";
          report << "  \"windows_process_memory_after_loop\": " << nlohmann::json{
              {"observed", process.observed}, {"working_set_bytes", process.workingSet},
              {"peak_working_set_bytes", process.peakWorkingSet}, {"private_commit_bytes", process.privateCommit},
              {"peak_private_commit_bytes", process.peakPrivateCommit}}.dump() << ",\n";
}

} // namespace cutum
