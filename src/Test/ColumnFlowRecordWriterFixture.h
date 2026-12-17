#pragma once
#include "Test/ColumnRecordWriterProvenanceFixture.h"
#include "World/Streaming/ColumnFlowExecutor.h"

namespace cutum::flow_record_writer_fixture
{
// Test-only observation of the original F04 allocation. This neither supplies
// a production origin nor changes scheduler capacity, binding or admission.
struct BirthWitness
{
  UWorld &world;
  UColumnFlowExecutor &flow;
  const ColumnWorkItem &input;
  uint64_t epoch{};
  std::array<size_t, 64> sizes{};
  size_t attempts{}, nodes{};
  bool common{true}, semantic{true};
  static inline BirthWitness *Active{};
  static void Observe(size_t bytes) noexcept
  {
    auto *w = Active;
    if (!w) return;
    if (w->attempts < w->sizes.size()) w->sizes[w->attempts] = bytes;
    ++w->attempts;
    auto &store = w->world.GetColumnRecords();
    const auto source = store.ReadBirthSource();
    if (bytes != 304 || store.Find(w->input.column) || !source.has_last ||
        source.last.column != w->input.column) return;
    ++w->nodes;
    w->common &= source.Known() && source.store == &store && source.world == &w->world &&
        source.last.api == ColumnRecordBirthCell::Intent &&
        source.last.value == static_cast<int>(w->input.kind) &&
        source.last.secondary == w->input.cy && source.last.priority == w->input.priority &&
        source.last.scan_full_focus == w->input.scan_full_focus && source.last.epoch == w->epoch;
    const auto &p = source.producer.View();
    w->semantic &= source.ProducerAttemptsUpper() == 1 && source.last_producer_valid &&
        p.world == &w->world && p.owner == &w->flow && p.input == &w->input &&
        p.position == glm::ivec3(w->input.column.x, w->input.cy, w->input.column.y);
  }
  struct Scope
  {
    explicit Scope(BirthWitness &w) { Active = &w; observation::BeforeAttempt = Observe; }
    ~Scope() { observation::BeforeAttempt = nullptr; Active = nullptr; }
  };
};

inline nlohmann::json RunBaseline()
{
  using Json = nlohmann::json;
  Json out = {{"schema", "column-flow-birth-baseline-b04.v1"}, {"status", "FAIL"},
      {"cases", Json::array()}, {"B04_complete", false}, {"M04_complete", false},
      {"N14_complete", false}, {"whole_N_qualified", false}};
  bool all_data = true, all_sources = true;
  try
  {
    for (unsigned kind = 0; kind < 4; ++kind)
    {
      UWorld world(nullptr, nullptr);
      UColumnFlowExecutor flow;
      const glm::ivec3 data(1000, 1, -1000);
      world.GetBlockWorld().SetBlock(data, 8);
      ColumnWorkItem item{};
      item.column = {-20 - static_cast<int>(kind), 30};
      item.kind = static_cast<ColumnWorkKind>(kind);
      item.cy = -4 + static_cast<int>(kind);
      item.priority = 61 + static_cast<int>(kind);
      item.scan_full_focus = kind % 2 != 0;
      const auto epoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      BirthWitness watch{world, flow, item, epoch};
      { BirthWitness::Scope observed(watch); flow.EnqueueForWorld(world, item); }
      const auto *record = world.GetColumnRecords().FindFlowIntents(item.column, epoch);
      bool data_ok = record && world.GetBlockWorld().GetBlock(data) == 8 &&
          flow.Scheduler().LiveCount() == 0 && !flow.HasTicketForWorld(world, item.column, item.kind);
      if (record)
      {
        for (unsigned k = 0; k < 4; ++k)
        {
          const auto &intent = record->flow_intent[k];
          data_ok &= intent.pending == (k == kind);
          if (k == kind) data_ok &= intent.cy == item.cy && intent.priority == item.priority &&
              intent.scan_full_focus == item.scan_full_focus;
        }
        data_ok &= record->flow_intent_generation != 0;
      }
      const auto before = world.GetColumnRecords().ReadBirthSource();
      flow.EnqueueForWorld(world, item);
      const bool hot_unchanged = world.GetColumnRecords().ReadBirthSource().Same(before);
      const bool observed = watch.attempts < watch.sizes.size() && watch.nodes == 1 && watch.common;
      Json sizes = Json::array();
      for (size_t i = 0; i < std::min(watch.attempts, watch.sizes.size()); ++i) sizes.push_back(watch.sizes[i]);
      all_data &= data_ok && hot_unchanged && observed;
      all_sources &= watch.semantic;
      out["cases"].push_back({{"kind", kind}, {"cy", item.cy}, {"priority", item.priority},
          {"scan_full_focus", item.scan_full_focus}, {"world_epoch", epoch},
          {"ordinary_requests", watch.attempts}, {"request_sizes", sizes},
          {"actual_node_requests", watch.nodes}, {"common_source_before_node", watch.common},
          {"semantic_source_before_node", watch.semantic}, {"data_and_exact_intent_preserved", data_ok},
          {"inactive_world_not_retargeted", flow.Scheduler().LiveCount() == 0},
          {"same_key_repeat_declares_zero", hot_unchanged}});
    }
    out["all_data_and_common_source_passed"] = all_data;
    out["all_semantic_sources_passed"] = all_sources;
    out["status"] = all_data && all_sources ? "PASS_BASELINE_ONLY_B04_OPEN" : "FAIL";
    if (all_data && !all_sources) out["failure"] = "actual F04 executor/input producer missing before record node";
  }
  catch (const std::exception &error) { out["exception"] = error.what(); }
  return out;
}
}
