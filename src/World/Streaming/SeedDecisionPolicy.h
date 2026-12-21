#pragma once
// BUDGET_MS: 0.0  // perf-root P4: measure via Tracy; kill-switch required for new heuristics

namespace cutum
{

/// A column preview cannot authorize publication. At commit the GPU seed
/// backend and the CPU path up to 2.5 ms only produce preview skylight.
/// Keep the existing idle, underfoot CPU full solve and queue all other work.
struct SeedDecisionInput
{
  bool underfeet{false};
  bool near_focus{false};
  bool can_seed{false};
  bool moving_cruise{false};
  double frame_ms{0.0};
  int pending_light_focus{0};
  bool preview_only_backend{true};
};

struct SeedDecision
{
  bool try_sync_seed{false};
  double budget_ms{0.0};
  bool priority_fifo{false};
};

inline SeedDecision EvaluateSeedDecision(const SeedDecisionInput &in)
{
  SeedDecision out;
  out.priority_fifo =
      in.underfeet || (in.near_focus &&
                       (in.moving_cruise || in.can_seed || in.pending_light_focus <= 20));
  if (!in.preview_only_backend && !in.moving_cruise && in.underfeet &&
      in.can_seed && in.frame_ms <= 28.0)
  {
    out.try_sync_seed = true;
    out.budget_ms = 3.5;
  }
  return out;
}

} // namespace cutum
