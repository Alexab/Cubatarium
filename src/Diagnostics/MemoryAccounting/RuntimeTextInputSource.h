#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeSettingsText.h"
#include "Core/Memory/StlSourceStorage.h"
#include <array>
#include <atomic>

namespace cutum
{
struct RuntimeTextInputSourceSnapshot
{
  // Exact default-allocator requests,not character counts. Fixed fields make
  // current spare-capacity histories observable without an allocation census.
  std::array<size_t,4> requests{}; // seed,pack,preset,owner label (or TLS name)
  NameStorageEnvelope payload;
  uintptr_t identity{};uint64_t incarnation{}; // Calling-thread name only.
};
inline RuntimeTextInputSourceSnapshot ComposeRuntimeTextInputRequests(
    std::array<size_t,4> requests,bool known,bool overflow=false) noexcept
{
  RuntimeTextInputSourceSnapshot out;out.requests=requests;out.payload={0,known&&!overflow,overflow};
  for(const size_t request:requests)NameStorageAdd(out.payload,request);
  return out;
}
inline RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(
    const ProceduralSettings &settings,const std::string *ownerLabel=nullptr) noexcept
{
  StlSourceStorage seed;seed.Text(settings.SeedText);
  StlSourceStorage pack;pack.Text(settings.WorldGenPackId);
  StlSourceStorage preset;preset.Text(settings.WorldGenPresetId); // Actual fixed preset request source.
  StlSourceStorage label;if(ownerLabel)label.Text(*ownerLabel);
  return ComposeRuntimeTextInputRequests({seed.bytes.requested,pack.bytes.requested,preset.bytes.requested,label.bytes.requested},
    seed.bytes.supported&&pack.bytes.supported&&preset.bytes.supported&&label.bytes.supported,
    seed.bytes.overflow||pack.bytes.overflow||preset.bytes.overflow||label.bytes.overflow);
}
inline RuntimeTextInputSourceSnapshot ReadRuntimeLabelInputSource(const std::string &text) noexcept
{
  StlSourceStorage source;source.Text(text);
  return ComposeRuntimeTextInputRequests({0,0,0,source.bytes.requested},source.bytes.supported,source.bytes.overflow);
}
// Exhaustion is unsupported,not identity reuse. The actual clock and thread
// key live in BlockRegistry.cpp;this checked operation also has finite controls.
inline uint64_t IssueRuntimeTextThreadIncarnation(std::atomic<uint64_t> &clock) noexcept
{
  auto previous=clock.load(std::memory_order_relaxed);
  do{if(previous==UINT64_MAX)return 0;}
  while(!clock.compare_exchange_weak(previous,previous+1,std::memory_order_relaxed));
  return previous+1;
}
class UWorld;struct WorldGenContext;class UPipelineChunkPopulator;
RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const UWorld &) noexcept;
RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const WorldGenContext &) noexcept;
RuntimeTextInputSourceSnapshot ReadRuntimeTextInputSource(const UPipelineChunkPopulator &) noexcept;
}
