#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <nlohmann/json_fwd.hpp>
namespace cutum {
class UCore;
class UWorld;
struct FastGenerationExitObservation;
struct FastGenerationExitProbe;
nlohmann::json RunStreamingSchedulerReinitProbe(const std::filesystem::path &replacement_root);
void RunStreamingGenerationShutdownProbe(UCore &core);
std::shared_ptr<FastGenerationExitProbe> ArmFastGenerationExitProbe(
    const char *path, const std::shared_ptr<UWorld> &world,
    const std::string &world_name, const std::string &flight_run_id,
    int frame_count, int exit_code);
FastGenerationExitObservation *ObserveFastGenerationExit(FastGenerationExitProbe *probe) noexcept;
int RecordFastGenerationExit(FastGenerationExitProbe &probe, int exit_code);
void RecordFastGenerationExitFailure(FastGenerationExitProbe &probe, const char *reason) noexcept;
}
