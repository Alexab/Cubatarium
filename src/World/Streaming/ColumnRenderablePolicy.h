#pragma once
#include "World/Math/ChunkRepairEnvelope.h"
#include <cstdint>
// BUDGET_MS: 0.0  // perf-root P4: measure via Tracy; kill-switch required for new heuristics

#include "World/Streaming/ColumnFlowScheduler.h"
#include "World/Streaming/VisualStagePolicy.h"

#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

/// A current published empty mesh with unresolved peer coverage remains a
/// FaceDebt obligation, but must not be reported as missing FirstMesh work.
inline bool ShouldClassifyMissingMeshAsFaceDebt(bool face_debt,
                                                bool stable_face_debt_only)
{
  return face_debt && stable_face_debt_only;
}

/// Pure SoT for sticky / stale-dark columns (TD-ARCH-026).
/// Hide only when there is no mesh; ticket always accompanies sticky/stale.
enum class ColumnSoTKind : uint8_t
{
  None = 0,
  StickyRemesh,
  StaleDark,
};

struct ColumnSoTDecision
{
  bool draw_ok{false};
  bool has_repair_ticket{false};
  ColumnSoTKind kind{ColumnSoTKind::None};
};

/// horiz>1 sticky/stale-dark path used by GetColumnRenderableState.
/// Era16 TD-052: has_real_repair_ticket must reflect ColumnFlow Contains and/or
/// StickyRemesh membership — never claim a ticket that does not exist.
/// Era32 I-L1: fully-dark drawable inside LitDrawable ring is not draw_ok.
inline ColumnSoTDecision ClassifyStickyStaleDarkSoT(
    bool has_mesh_or_gpu, bool sticky, bool stale_dark_with_mesh,
    int64_t horiz_from_focus, bool has_real_repair_ticket = false,
    bool fully_dark_drawable = false,
    int lit_ring = kVisualStageLitDrawableHoriz)
{
  ColumnSoTDecision out;
  if (horiz_from_focus <= 1)
  {
    return out;
  }
  const bool dark_unfinished =
      fully_dark_drawable && horiz_from_focus <= lit_ring;
  if (sticky)
  {
    out.kind = ColumnSoTKind::StickyRemesh;
    out.has_repair_ticket = has_real_repair_ticket || sticky;
    out.draw_ok = has_mesh_or_gpu && !dark_unfinished;
    return out;
  }
  if (stale_dark_with_mesh)
  {
    out.kind = ColumnSoTKind::StaleDark;
    out.has_repair_ticket = has_real_repair_ticket;
    // draw-when-meshed hinterland; LitDrawable ring waits Relight-before-draw.
    out.draw_ok = !dark_unfinished;
    return out;
  }
  return out;
}

/// UnlitFirstMesh is a provisional ambient preview. Keep the general
/// LitDrawable ring behind relight, but let the single nearest missing hole
/// use that preview so a queued light calculation cannot leave the leading
/// visible chunk empty.
inline bool AllowUnlitFirstMesh(bool has_mesh, int64_t horiz_from_focus,
                                bool is_nearest_missing, bool in_focus,
                                int near_r = kVisualStageLitDrawableHoriz)
{
  if (has_mesh || !in_focus)
  {
    return false;
  }
  return horiz_from_focus > near_r || is_nearest_missing;
}

/// Void-edge / VisibleBlack debt: Relight-first (mesh dark + light field 0).
/// No RemeshSeam — remesh alone cannot invent light (manual 190350 / Era32 P1).
template <typename Queue>
inline void EnqueueVoidDarkRelightTickets(
    Queue &scheduler, glm::ivec2 focus,
    const std::vector<glm::ivec2> &void_dark_cols)
{
  auto near_dist = [&](glm::ivec2 col) {
    return ChunkRepairHorizontalDistance(col, focus);
  };
  for (const glm::ivec2 &col : void_dark_cols)
  {
    const auto d = near_dist(col);
    const int prio_boost = d <= 2 ? 25 : 0;
    scheduler.Enqueue(col, ColumnWorkKind::RelightThenMesh, 50 + prio_boost);
  }
}

/// VisibleBlack Hide⇒Ticket: RelightThenMesh (+ Promote) — same as void.
template <typename Queue>
inline void EnqueueVisibleBlackRepairTickets(
    Queue &scheduler, glm::ivec2 focus,
    const std::vector<glm::ivec2> &cols)
{
  EnqueueVoidDarkRelightTickets(scheduler, focus, cols);
}

/// Enqueue FirstMesh / RelightThenMesh for sticky + stale-dark columns
/// (ColPipe P1: no RemeshSeam proxy spam; void-class uses EnqueueVoidDark*).
template <typename Queue>
inline void EnqueueStickyStaleRepairTickets(
    Queue &scheduler, glm::ivec2 focus,
    const std::vector<glm::ivec2> &sticky_cols,
    const std::vector<glm::ivec2> &stale_dark_cols)
{
  auto near_dist = [&](glm::ivec2 col) {
    return ChunkRepairHorizontalDistance(col, focus);
  };
  for (const glm::ivec2 &col : sticky_cols)
  {
    scheduler.Enqueue(col, ColumnWorkKind::FirstMesh, 30);
  }
  for (const glm::ivec2 &stale_col : stale_dark_cols)
  {
    const auto d = near_dist(stale_col);
    const int prio_boost = d <= 2 ? 20 : 0;
    scheduler.Enqueue(stale_col, ColumnWorkKind::RelightThenMesh,
                      28 + prio_boost);
  }
}

} // namespace cutum
