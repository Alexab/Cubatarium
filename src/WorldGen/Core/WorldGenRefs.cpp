#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include "Diagnostics/MemoryAccounting/FeaturesRefsRetainedSource.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include "WorldGen/Core/WorldGenContentPinTls.h"
#include <atomic>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

std::shared_ptr<const WorldGenRefsCatalog> UWorldGenRefs::Active =
    std::make_shared<WorldGenRefsCatalog>();
ImmutableCatalogInputSource UWorldGenRefs::ActiveSource=[] {
  RefsInputSource body;ImmutableCatalogInputSource source;CaptureInputSource(source,Active,body.Finish(*Active));return source;
}();
std::mutex UWorldGenRefs::ActiveSourceMutex;

std::shared_ptr<const WorldGenRefsCatalog> CompileWorldGenRefsCatalog(const nlohmann::json &root,ImmutableCatalogInputSource *completedSource)
{
  if(completedSource)*completedSource={};
  if (!root.contains("slots") || !root["slots"].is_object()) return {};
  RefsInputSource source;
  auto next = std::make_shared<WorldGenRefsCatalog>();
  for (const auto &[slotName, slotVal] : root["slots"].items())
  {
    if (!slotVal.is_object())
    {
      continue;
    }
    WorldGenSlotSpec spec;
    if (slotVal.contains("block_names") && slotVal["block_names"].is_array())
    {
      for (const auto &name : slotVal["block_names"])
      {
        if (name.is_string())
        {
          spec.BlockNames.push_back(name.get<std::string>());
        }
      }
    }
    if (spec.BlockNames.empty())
    {
      spec.BlockNames.push_back(slotName);
    }
    if (slotVal.contains("fallback_slot") && slotVal["fallback_slot"].is_string())
    {
      spec.FallbackSlot = slotVal["fallback_slot"].get<std::string>();
    }
    source.BeforeRow(slotName,spec); // Fresh key and slot children before adoption.
    (*next)[slotName] = std::move(spec);
  }
  if(!next->empty()&&completedSource)UWorldGenRefs::CaptureInputSource(*completedSource,next,source.Finish(*next));
  return next->empty() ? std::shared_ptr<const WorldGenRefsCatalog>{} : next;
}

bool UWorldGenRefs::LoadFromFile(const std::filesystem::path &path)
{
  const WorldGenBuildLifetime building(WorldGenBuildLifetime::Kind::Refs);
  std::shared_ptr<const WorldGenRefsCatalog> next;
  ImmutableCatalogInputSource nextSource;
  std::ifstream in(path);
  if (!in.is_open())
  {
    std::cerr << "WorldGenRefs: could not open " << path << std::endl;
    return false;
  }
  try
  {
    const auto root = ParseAndCloseCatalogFileJson(in,CatalogJsonKind::Refs);
    if (!root.contains("slots") || !root["slots"].is_object())
    {
      std::cerr << "WorldGenRefs: missing slots object in " << path << std::endl;
      return false;
    }
    next = CompileWorldGenRefsCatalog(root,&nextSource);
  }
  catch (const nlohmann::json::exception &e)
  {
    std::cerr << "WorldGenRefs: parse error " << path << ": " << e.what()
              << std::endl;
    return false;
  }
  if (!next) return false;
  {
    std::lock_guard<std::mutex> lock(ActiveSourceMutex);
    WorldGenPublicationHistory::Publish(Active,ActiveSource,std::move(next),nextSource,
                                        &WorldGenPublicationHistory::RefRows);
  }
  return true;
}

void UWorldGenRefs::CaptureInputSource(ImmutableCatalogInputSource &out,const std::shared_ptr<const WorldGenRefsCatalog> &root,const NameStorageEnvelope &body) noexcept
{out.Declare(root,ImmutableCatalogInputSource::Kind::Refs,body);}
CatalogInputSourcePublication<WorldGenRefsCatalog> UWorldGenRefs::GetInputSourceSnapshot()
{std::lock_guard<std::mutex> lock(ActiveSourceMutex);return {GetSnapshot(),ActiveSource};}
size_t UWorldGenRefs::InputSourcePublicationInlineBytes() noexcept
{return sizeof(Active)+sizeof(ActiveSource)+sizeof(ActiveSourceMutex);}

std::shared_ptr<const WorldGenRefsCatalog> UWorldGenRefs::GetSnapshot()
{
  return std::atomic_load_explicit(&Active, std::memory_order_acquire);
}

std::shared_ptr<const WorldGenRefsCatalog> &UWorldGenRefs::ThreadReadKeep()
{thread_local std::shared_ptr<const WorldGenRefsCatalog> keep;return keep;}

std::shared_ptr<const WorldGenRefsCatalog> UWorldGenRefs::GetThreadReadSnapshot()
{return ThreadReadKeep();}

void UWorldGenRefs::ReleaseThreadRead() noexcept
{ThreadReadKeep().reset();}

const WorldGenSlotSpec *UWorldGenRefs::GetSlot(const std::string &slotName)
{
  if (const WorldGenContentSnapshot *pin = GetPinnedWorldGenContent())
  {
    if (pin->Refs)
    {
      const auto it = pin->Refs->find(slotName);
      if (it == pin->Refs->end())
      {
        return nullptr;
      }
      return &it->second;
    }
  }
  auto &keep=ThreadReadKeep();
  keep = GetSnapshot();
  const auto it = keep->find(slotName);
  if (it == keep->end())
  {
    return nullptr;
  }
  return &it->second;
}

bool UWorldGenRefs::IsLoaded()
{
  const auto snap = GetSnapshot();
  return snap && !snap->empty();
}

} // namespace cutum
