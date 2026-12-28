#pragma once
#include "Diagnostics/MemoryAccounting/CatalogInputHistory.h"
#include "Diagnostics/MemoryAccounting/PackPublicationHistory.h"
#include "WorldGen/Core/WorldGenContentPin.h"
#include <thread>
#include <functional>
#include <sstream>

namespace cutum::runtime_text_nine_families_fixture
{
inline nlohmann::json CheckInputHistory(CatalogInputHistory::CurrentInputs current,
    const std::filesystem::path &folder,const std::shared_ptr<UTextureBaseStorage> &sharedBase)
{
  using Role=CatalogHolder;
  using Held=CatalogHeldInput;
  using History=CatalogInputHistory;
  const auto require=[](bool pass,const char *label){if (!pass) throw std::runtime_error(label);};
  CatalogOwnerSourceDomain members;
  const std::vector<Held> empty;
  const auto original=History::Read(current,empty,members);
  require(original && original->binding.supplied_families==511,"all typed versions");
  for (size_t i=0;i<current.size();++i)
  {
    auto omitted=current;
    omitted[i]={};
    require(!History::Read(omitted,empty,members),"missing current family");
  }
  PackPublicationHistory::Entry storage[1],sample[1];
  PackPublicationHistory history(storage,1);
  size_t count=0;
  {
    PackPublicationHistory nested(nullptr,0);
    require(!nested.Read(sample,1,count),"nested observation");
  }
  const auto oldBytes=current[0].Current();
  auto registry=UWorldGenPack::GetSnapshot()->BiomeRegistry;
  auto image=UWorldGenPack::GetSnapshot()->BiomeMapImage;
  std::function<bool()> callback=[snapshot=CaptureWorldGenContentSnapshot()]{
    UWorldGenContentPinScope pin(snapshot);
    return snapshot.Pack && snapshot.Biomes && snapshot.Pack->BiomeMapImage &&
           &UWorldGenPack::Get()==snapshot.Pack.get() && UWorldGenPack::GetSnapshot()!=snapshot.Pack;
  };
  pack_registry_input_source_fixture::MakeInput(folder,false);
  require(UWorldGenPack::LoadFromDirectory(folder.string()),"publish replacement pack");
  bool pinned=false;
  std::thread worker([&]{pinned=callback();});
  worker.join();
  require(!history.Read(nullptr,0,count) && !count && history.Read(sample,1,count) && count==1,
          "complete swap sample");
  const auto old=ReadPackRegistryInputFamily({sample[0].pack.lock(),sample[0].source});
  require(pinned && old.SameObjects(current[0]) && old.Current().supported && !History::Read(current,empty,members),
          "old callback owner is not the active publication");
  current[0]=ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot());
  const auto next=current[0].Current();
  require(next.supported && next.decoder_request_bytes && oldBytes.decoder_request_bytes,"image versions");

  auto building=std::make_shared<ProceduralSettings>();
  building->SeedText.assign(131072,'v');
  auto twin=std::make_shared<ProceduralSettings>(*building);
  auto source=ReadRuntimeTextInputFamily(building);
  const auto large=source.Current().requested_heap_upper;
  std::istringstream input("{\"id\":\"history\",\"values\":[1,2,3,4]}");
  auto document=ManagedCatalogDocument::ReadStream(input,folder/"history.json",CatalogJsonKind::Pack);
  auto managed=ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack);
  std::vector<Held> extra{{old,Role::Escaped},{old,Role::Callback},{source,Role::Construction},
      {current[8],Role::Callback},{ReadRuntimeTextInputFamily(twin),Role::Escaped},{managed,Role::Construction}};
  const auto joined=History::Read(current,extra,members);
  require(joined && joined->aliases==2 && joined->escaped==1 && joined->callbacks==1 &&
          joined->construction==2 && joined->domain.escaped_root_slots==2 &&
          joined->domain.construction_root_slots==2,"distinct live versions and aliases");
  const auto &binding=joined->binding;
  require(binding.families[0].requested_heap_upper==std::max(oldBytes.requested_heap_upper,next.requested_heap_upper) &&
          binding.families[0].decoder_request_bytes==std::max(oldBytes.decoder_request_bytes,next.decoder_request_bytes) &&
          binding.families[5].requested_heap_upper==std::max(current[5].Current().requested_heap_upper,document->Payload().requested) &&
          binding.families[8].requested_heap_upper==large && large>current[8].Current().requested_heap_upper &&
          binding.runtime_text_copies==original->binding.runtime_text_copies+4 &&
          !binding.runtime_history_known && !binding.covered_rows &&
          !BoundCatalogOwnerSource(joined->domain).supported,"maximum payload and partial coverage");
  std::reverse(extra.begin(),extra.end());
  const auto reverse=History::Read(current,extra,members);
  require(reverse && reverse->aliases==2 && reverse->callbacks==1 && reverse->construction==2 &&
          reverse->escaped==1,"role order");
  const auto reject=[&](Held bad){
    extra.push_back(bad);
    require(!History::Read(current,extra,members),"unknown or ambiguous input");
    extra.pop_back();
  };
  reject({{},Role::Callback});
  reject({source,static_cast<Role>(99)});
  reject({ReadCpuTextureInputFamily(sharedBase),Role::Escaped});
  auto huge=members;
  huge.escaped_root_slots=SIZE_MAX;
  require(!History::Read(current,extra,huge),"overflow");
  building->SeedText.append(262144,'x');
  require(!History::Read(current,extra,members),"stale storage version");
  for (auto &entry:extra) if (entry.source.SameObjects(source)) entry.source=ReadRuntimeTextInputFamily(building);
  require(bool(History::Read(current,extra,members)),"recaptured storage version");
  callback={};
  ReleaseCallingThreadCatalogReads();
  require(!old.Current().supported && !History::Read(current,extra,members),"last old pack callback retired");
  require(!history.Read(sample,1,count) && !count,"detached children");
  registry.reset();
  require(!history.Read(sample,1,count) && !count,"detached image");
  image.reset();
  require(history.Read(sample,1,count) && !count,"retired children");
  extra.clear();
  building.reset();twin.reset();document.reset();
  const auto retired=History::Read(current,extra,members);
  require(retired && !managed.Current().supported && !retired->domain.escaped_root_slots &&
          !retired->domain.construction_root_slots &&
          retired->binding.families[8].requested_heap_upper==current[8].Current().requested_heap_upper,
          "retirement recomputes maximum");
  auto first=CaptureWorldGenContentSnapshot();
  require(UWorldGenPack::LoadFromDirectory(folder.string()) && history.Read(sample,1,count) &&
          count==1 && sample[0].pack.lock()==first.Pack,"reuse released slot");
  auto second=CaptureWorldGenContentSnapshot();
  require(UWorldGenPack::LoadFromDirectory(folder.string()) && UWorldGenPack::GetSnapshot()!=second.Pack &&
          !history.Read(sample,1,count) && !count,"observation overflow preserves reload");
  first={};second={};
  require(!history.Read(sample,1,count),"lost observation remains incomplete");
  return {{"pinned",pinned},{"retired",true},{"overflow_refused",true},
          {"observer_bytes",PackPublicationHistory::ObserverBytes()},{"entry_bytes",sizeof(storage)},
          {"scope_bytes",sizeof(history)},
          {"status","PASS"},{"families",binding.supplied_families},{"aliases",joined->aliases},
          {"escaped",joined->escaped},{"callbacks",joined->callbacks},{"construction",joined->construction},
          {"live_text",large},{"retired_text",retired->binding.families[8].requested_heap_upper},
          {"image_decoder",binding.families[0].decoder_request_bytes},{"managed_payload",binding.families[5].requested_heap_upper},
          {"whole_history",binding.runtime_history_known},{"owner_rows",binding.covered_rows}};
}
}
