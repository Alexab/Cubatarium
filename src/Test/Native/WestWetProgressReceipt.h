#pragma once

#include "Render/Diagnostics/WestWetProgress.h"
#include "World/Core/World.h"
#include "World/Mesh/WorldMeshService.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

namespace cutum
{

class WestWetProgressReceipt
{
public:
  static std::unique_ptr<WestWetProgressReceipt> Create() noexcept
  {
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    const auto *output=std::getenv("CUBA_WEST_WET_PROGRESS_PATH");
    if (!output||!*output)
      return {};
    try
    {
      const auto *packet=std::getenv("CUBA_WEST_WET_PACKET_PATH");
      const auto *world=std::getenv("CUBA_WEST_WET_PACKET_WORLD");
      const auto path=std::filesystem::path(output).lexically_normal();
      if (!packet||!*packet||!world||!*world)
        return {};
      const auto packetPath=std::filesystem::path(packet).lexically_normal();
      if (path==packetPath||path.filename()!="west-wet-progress.jsonl"||
          path.parent_path()!=packetPath.parent_path())
      {
        std::fprintf(stderr,"[WestWetProgress] invalid separate receipt request\n");
        return {};
      }
      std::unique_ptr<WestWetProgressReceipt> result(new WestWetProgressReceipt(world));
#if defined(_WIN32)
      result->File_=_wfopen(path.c_str(),L"wbx");
#else
      result->File_=std::fopen(path.c_str(),"wbx");
#endif
      if (result->File_)
        return result;
    }
    catch (...) {}
    std::fprintf(stderr,"[WestWetProgress] fresh receipt open failed\n");
#endif
    return {};
  }

  ~WestWetProgressReceipt()
  {
    west_wet_progress::Active=nullptr;
    if (File_ && std::fclose(File_)!=0)
      std::fprintf(stderr,"[WestWetProgress] receipt close failed\n");
  }

  void StartFrame(const UWorld *world,uint64_t lastPaint) noexcept
  {
    west_wet_progress::Active=nullptr;
    if (!File_||Failed_||!world)
      return;
    if (world!=World_)
    {
      World_=nullptr;
      try
      {
        if (world->GetWorldName()!=WorldName_)
          return;
        World_=world;
      }
      catch (...) { return; }
    }
    FirstPaint_=lastPaint;
    Row_={};
    west_wet_progress::Active=&Row_;
  }

  void FinishFrame(const UWorld *world,uint64_t paint) noexcept
  {
    if (west_wet_progress::Active!=&Row_)
      return;
    west_wet_progress::Active=nullptr;
    if (!world||world!=World_||paint==FirstPaint_)
      return;
    try
    {
      // A cooperative replacement can reuse the UWorld address.
      if (world->GetWorldName()!=WorldName_)
      {
        World_=nullptr;
        return;
      }
      const auto &cache=world->GetMeshService().GetCache();
      const auto &r=Row_;
      const auto &scan=r.SelectedScan;
      const nlohmann::json row={
          {"schema","s6.02.west-selected-ground-progress-reject.v3"},
          {"world",WorldName_},{"world_epoch",cache.GetCaptureStore().WorldEpoch()},
          {"streaming_frame_epoch",world->GetStreamingFrameEpoch()},{"paint",paint},
          {"ground",{1,0,3}},
          {"early",{{"ground",{r.EarlyGround.x,r.EarlyGround.y,r.EarlyGround.z}},
              {"cursor_before",r.EarlyCursorBefore},{"cursor_after",r.EarlyCursorAfter},
              {"columns",r.EarlyColumns},{"shared_remaining_ms",r.EarlySharedRemainingMs},
              {"refreshes_sharing_allowance",r.RefreshesUsingEarlyBudget},
              {"combined_columns",r.CombinedColumns}}},
          {"refresh",{{"calls",r.RefreshCalls},{"shared_budget_ms",r.RefreshSharedBudgetMs},
              {"shared_remaining_ms",r.RefreshSharedRemainingMs},
              {"had_active_before",r.HadActiveBefore},
              {"active_before",{r.ActiveBefore.x,r.ActiveBefore.y,r.ActiveBefore.z}},
              {"had_active_after",r.HadActiveAfter},
              {"active_after",{r.ActiveAfter.x,r.ActiveAfter.y,r.ActiveAfter.z}}}},
          {"scan",{{"offers",r.Offers},{"other_offers",r.OtherOffers},{"blocked_by_other",r.BlockedByOther},
              {"blocking_cursor_on_offer",r.BlockingCursorOnOffer},
              {"cached",r.Cached},{"steps",scan.Steps},{"starts",scan.Starts},
              {"first_cursor",scan.FirstCursor},{"last_cursor",scan.LastCursor},
              {"accepted_columns",scan.AcceptedColumns},{"source_resets",scan.Resets},
              {"source_reset_mask",scan.ResetMask},{"dirty_invalidations",r.DirtyInvalidations},
              {"dirty_resets",r.DirtyResets},{"cancellations",r.Cancellations},
              {"world_clears",r.WorldClears}}},
          {"refusal",Refusals(scan)},
          {"last_other_scan",Other(r.LastOther)},
          {"blocking_other_scan",Other(r.BlockingScan)},
          {"publication",{{"cpu_complete",scan.CpuComplete},{"cache_install",r.CacheInstall},
              {"cache_refusal",r.CacheRefusal},{"stage_refusal",r.StageRefusal},
              {"stage_acknowledged",r.StageAcknowledged},{"dirty_upload_calls",r.DirtyUploads},
              {"full_upload_calls_covering_staged_tile",r.FullUploadsOfStagedTile}}},
          {"observer",{{"probe",r.Probe},{"begin_calls",r.BeginCalls},{"begin",r.Begin},
              {"view_observed",r.ViewObserved},{"eye",{r.Eye.x,r.Eye.y,r.Eye.z}},
              {"viewport",{r.Viewport[0],r.Viewport[1],r.Viewport[2],r.Viewport[3]}},
              {"local_state_observed",r.LocalStateObserved},{"local_flags",r.LocalFlags},
              {"direct_target_calls",r.DirectTargetCalls},{"target_attempts",r.TargetAttempts},
              {"armed",r.Armed},{"words_read",r.WordsRead},{"draw_finished",r.DrawFinished},
              {"fragment_invocations",r.FragmentInvocations},{"draw_result",r.DrawResult},
              {"draw_refusal",static_cast<const char *>(r.DrawRefusal)},{"packet_write",r.Write}}}};
      const auto text=row.dump();
      if (std::fwrite(text.data(),1,text.size(),File_)==text.size()&&std::fputc('\n',File_)!=EOF)
        return;
    }
    catch (...) {}
    Failed_=true;
    std::fprintf(stderr,"[WestWetProgress] receipt emission failed\n");
  }

  void DisarmFrame() noexcept
  {
    if (west_wet_progress::Active==&Row_)
      west_wet_progress::Active=nullptr;
  }

private:
  static nlohmann::json Refusals(const west_wet_progress::ScanProgress &scan)
  {
    return {{"estimated_budget",scan.EstimateRefusals},{"local_clock",scan.ClockRefusals},
        {"shared_deadline",scan.SharedDeadlineRefusals},{"last_estimate_left_ms",scan.LastEstimateLeftMs},
        {"last_local_left_ms",scan.LastLocalLeftMs},{"last_shared_budget_ms",scan.LastSharedBudgetMs},
        {"last_shared_remaining_ms",scan.LastSharedRemainingMs}};
  }

  static nlohmann::json Other(const west_wet_progress::OtherScan &entry)
  {
    if (!entry.Observed)
      return nullptr;
    const auto &scan=entry.Progress;
    return {{"ground",{entry.Key.x,entry.Key.y,entry.Key.z}},
        {"steps",scan.Steps},{"starts",scan.Starts},{"first_cursor",scan.FirstCursor},
        {"last_cursor",scan.LastCursor},{"accepted_columns",scan.AcceptedColumns},
        {"source_resets",scan.Resets},{"source_reset_mask",scan.ResetMask},
        {"cpu_complete",scan.CpuComplete},{"refusal",Refusals(scan)}};
  }

  explicit WestWetProgressReceipt(const char *world):WorldName_(world) {}
  std::FILE *File_{};
  const std::string WorldName_;
  const UWorld *World_{};
  uint64_t FirstPaint_{};
  west_wet_progress::Paint Row_{};
  bool Failed_{};
};

} // namespace cutum
