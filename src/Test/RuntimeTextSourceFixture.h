#pragma once
#include "Diagnostics/MemoryAccounting/RuntimeTextInputSource.h"
#include "WorldGen/Core/IUChunkPopulator.h"
#include "Diagnostics/MemoryAccounting/RuntimeCoreInlineLayout.h"
#include <optional>
namespace cutum::runtime_text_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;
inline void ReleaseNames() noexcept
{UBlockRegistry::ReleaseThreadName();UBlockMergeRegistry::ReleaseCallingThreadTypeName();}
// Keep the observer's original zero-live/zero-block precondition. Report a
// finite fixture diagnostic rather than terminating before the JSON receipt.
class CheckedScope
{
  std::optional<observation::Scope> Epoch;
public:
  explicit CheckedScope(size_t failure=SIZE_MAX)
  {
    const auto before=observation::Snapshot();
    if(before.active||before.live||before.blocks)
      throw std::runtime_error("nonempty observed epoch before next case:live="+std::to_string(before.live)+",blocks="+std::to_string(before.blocks));
    Epoch.emplace(failure);
  }
};
inline void Author(ProceduralSettings &value)
{value.SeedText.assign(8193,'s');value.WorldGenPackId.assign(61,'p');value.WorldGenPresetId.assign(4097,'r');}
inline bool Values(const ProceduralSettings &value)
{return value.SeedText==std::string(8193,'s')&&value.WorldGenPackId==std::string(61,'p')&&value.WorldGenPresetId==std::string(4097,'r');}
// Test-only independent fixed-field request oracle. Exact ordinary requests
// below provide a separate allocator observation;production never calls this.
inline size_t Request(const std::string &text)
{
  const auto data=reinterpret_cast<uintptr_t>(text.data()),root=reinterpret_cast<uintptr_t>(&text);
  if(data>=root&&data-root<sizeof(text))return 0;
  const size_t bytes=text.capacity()+1;return bytes+(bytes>=4096?39:0);
}
inline bool Exact(const RuntimeTextInputSourceSnapshot &source,const ProceduralSettings &settings,const std::string *label=nullptr)
{
  const std::array<size_t,4> expected{Request(settings.SeedText),Request(settings.WorldGenPackId),Request(settings.WorldGenPresetId),label?Request(*label):0};
  size_t sum=0;for(auto n:expected)sum+=n;
  return source.payload.supported&&!source.payload.overflow&&source.requests==expected&&source.payload.requested==sum;
}
template<class Populate,class Oracle>Json ObserveSettings(Populate populate,Oracle oracle)
{
  std::optional<ProceduralSettings> owner;observation::Counts counts;bool operation=false;
  {CheckedScope epoch;owner.emplace();operation=populate(*owner);counts=observation::Snapshot();}
  const auto source=ReadRuntimeTextInputSource(*owner);const bool exact=Exact(source,*owner)&&source.payload.requested==counts.live;
  const bool values=oracle(*owner);owner.reset();const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
  return {{"pass",operation&&exact&&values&&zero},{"source",source.payload.requested},{"ordinary",counts.live},{"fields",source.requests},{"attempts",counts.attempts},{"values",values},{"retired",zero}};
}
inline Json ObserveName(UBlockRegistry &registry,BlockId id,const std::string &expected)
{
  ReleaseNames();observation::Counts counts;bool values=false;
  {CheckedScope epoch;values=registry.GetTypeNameById(id)==expected;counts=observation::Snapshot();}
  const auto source=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();
  const bool exact=source.payload.supported&&!source.payload.overflow&&source.payload.requested==counts.live&&source.requests[3]==Request(UBlockRegistry::GetThreadNameForCensus())&&source.requests[0]==Request(UBlockMergeRegistry::CallingThreadTypeNameForStorage());
  ReleaseNames();const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
  return {{"pass",exact&&values&&zero},{"source",source.payload.requested},{"ordinary",counts.live},{"attempts",counts.attempts},{"values",values},{"retired",zero},{"incarnation",source.incarnation}};
}
inline int Run(const char *reportPath)
{
  const fs::path output(reportPath);if(fs::exists(output))return 2;
  Json report={{"schema","runtime-text-source-rt1.v1"},{"cases",Json::array()},{"observations",Json::array()},{"boundary_checks",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool pass){report["cases"].push_back({{"id",id},{"pass",pass}});if(!pass)++failures;};
  const auto observed=[&](const char *label,Json value){const bool pass=value["pass"].get<bool>();report["observations"].push_back({{"label",label},{"value",std::move(value)}});return pass;};
  try{
    ProceduralSettings boundary;Author(boundary);const auto boundarySource=ReadRuntimeTextInputSource(boundary);
    const bool values=Values(boundary),backing=Request(boundary.SeedText)>8193&&Request(boundary.WorldGenPresetId)>4097;
    const bool known=Exact(boundarySource,boundary);
    for(const auto &[label,pass]:std::array<std::pair<const char*,bool>,3>{{{"complete_string_values",values},{"independent_external_backing",backing},{"exact_fixed_source",known}}})
      report["boundary_checks"].push_back({{"check",label},{"pass",pass}});
    if(!values||!backing||!known){report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining"]="NOT_RUN_EXPECTED_CONTROL_BOUNDARY";std::ofstream stream(output);stream<<report.dump(2)<<'\n';return stream?1:2;}
    bool defaults=false;{CheckedScope epoch(0);ProceduralSettings value;const auto source=ReadRuntimeTextInputSource(value);defaults=source.payload.supported&&!source.payload.requested&&!observation::Snapshot().attempts;}
    check("R01",defaults);
    check("R02",observed("three_long_settings",ObserveSettings([](auto &v){Author(v);return true;},Values)));
    bool retained=false;const bool spare=observed("spare_short_empty_settings",ObserveSettings([&](auto &v){Author(v);v.SeedText.reserve(262144);v.SeedText.clear();v.WorldGenPackId="p";v.WorldGenPresetId="";retained=ReadRuntimeTextInputSource(v).payload.requested>262144;return retained;},[](const auto &v){return v.SeedText.empty()&&v.WorldGenPackId=="p"&&v.WorldGenPresetId.empty();}));
    bool release=false;{CheckedScope epoch;ProceduralSettings v;Author(v);ReleaseRuntimeSettingsText(v);release=ReadRuntimeTextInputSource(v).payload.supported&&!ReadRuntimeTextInputSource(v).payload.requested&&!observation::Snapshot().live;}
    check("R03",spare&&retained&&release);
    const bool copy=observed("settings_copy",ObserveSettings([&](auto &v){v=ProceduralSettings(boundary);return true;},Values));
    const bool assignment=observed("settings_copy_assignment_retains_capacity",ObserveSettings([&](auto &v){v.SeedText.reserve(262144);v=boundary;return v.SeedText.capacity()>=262144;},Values));check("R04",copy&&assignment);
    bool donor=false;const bool moved=observed("settings_move",ObserveSettings([&](auto &v){ProceduralSettings input;Author(input);v=std::move(input);donor=ReadRuntimeTextInputSource(input).payload.supported&&!ReadRuntimeTextInputSource(input).payload.requested;return donor;},Values));
    const bool swapped=observed("settings_swap",ObserveSettings([](auto &v){v.SeedText.assign(65,'o');ProceduralSettings next;Author(next);std::swap(v,next);return next.SeedText==std::string(65,'o');},Values));check("R05",moved&&swapped&&donor);
    const auto overflow=ComposeRuntimeTextInputRequests({SIZE_MAX,1,0,0},true),unknown=ComposeRuntimeTextInputRequests({1,2,3,4},false);
    std::atomic<uint64_t> exhausted{UINT64_MAX};check("R06",overflow.payload.overflow&&!overflow.payload.supported&&!unknown.payload.supported&&IssueRuntimeTextThreadIncarnation(exhausted)==0&&!std::is_constructible_v<CatalogInputVersionSource,RuntimeTextInputSourceSnapshot>);

    std::optional<UWorld> world;world.emplace(nullptr,nullptr);observation::Counts worldCounts;std::string ownerLabel(137,'o');bool worldValues=false;
    {CheckedScope epoch;world->SetProceduralSettings(boundary,false);world->SetResourcePackSelection({}, {},ownerLabel);worldCounts=observation::Snapshot();}
    auto worldSource=ReadRuntimeTextInputSource(*world);const bool worldExact=Exact(worldSource,world->GetProceduralSettings(),&world->GetWorldgenOwnerPackId())&&worldSource.payload.requested==worldCounts.live;
    ProceduralSettings small;small.SeedText="short";world->SetProceduralSettings(small,false);world->SetResourcePackSelection({}, {},"owner");
    worldSource=ReadRuntimeTextInputSource(*world);worldValues=world->GetProceduralSettings().SeedText=="short"&&world->GetWorldgenOwnerPackId()=="owner"&&worldSource.payload.requested==worldCounts.live;
    report["world"]={{"source",worldSource.payload.requested},{"ordinary",worldCounts.live},{"exact",worldExact},{"retained_assignment",worldValues}};
    world.reset();const bool worldZero=!observation::Snapshot().live&&!observation::Snapshot().blocks;check("R07",worldExact&&worldValues&&worldZero);

    auto definitions=MakePipelineStorageDefinitions();UBlockRegistry registry(nullptr,definitions);UBlockWorld blockWorld;
    std::optional<WorldGenContext> context;observation::Counts contextCounts;
    {CheckedScope epoch;context.emplace(blockWorld,registry,boundary);context->WorldgenOwnerPackId=ownerLabel;contextCounts=observation::Snapshot();}
    const auto contextSource=ReadRuntimeTextInputSource(*context);const bool contextExact=Exact(contextSource,context->Settings,&context->WorldgenOwnerPackId)&&contextSource.payload.requested==contextCounts.live&&Values(context->Settings);
    context->Settings=ProceduralSettings(boundary);const bool refresh=Exact(ReadRuntimeTextInputSource(*context),context->Settings,&context->WorldgenOwnerPackId);
    ReleaseRuntimeSettingsText(context->Settings);std::string{}.swap(context->WorldgenOwnerPackId);const bool contextRelease=!ReadRuntimeTextInputSource(*context).payload.requested;
    context.reset();check("R08",contextExact&&refresh&&contextRelease&&!observation::Snapshot().live&&!observation::Snapshot().blocks);
    report["context"]={{"source",contextSource.payload.requested},{"ordinary",contextCounts.live},{"exact",contextExact},{"refresh",refresh},{"release",contextRelease}};

    std::optional<UColumnSampleBuilder> sample;observation::Counts sampleCounts;
    {CheckedScope epoch;sample.emplace(nullptr,nullptr,boundary);sampleCounts=observation::Snapshot();}
    ProceduralSettings stripped=boundary;ReleaseRuntimeSettingsText(stripped);UColumnSampleBuilder neutral(nullptr,nullptr,stripped);
    const auto a=sample->Build(9,-12),b=neutral.Build(9,-12);const auto sampleSource=sample->GetRuntimeTextInputSourceSnapshot();
    const bool sampleValues=a.RawSurfaceY==b.RawSurfaceY&&a.SurfaceY==b.SurfaceY&&a.PreliminarySurfaceY==b.PreliminarySurfaceY&&a.MacroHeight01==b.MacroHeight01&&Values(boundary);
    check("R09",sampleSource.payload.supported&&!sampleSource.payload.requested&&!sample->GetRetainedSettingsTextCapacityBytes()&&!sampleCounts.live&&sampleCounts.attempts>=3&&sampleValues);
    report["sampling"]={{"source",sampleSource.payload.requested},{"ordinary",sampleCounts.live},{"copy_then_release_attempts",sampleCounts.attempts},{"sampling_values",sampleValues}};sample.reset();

    std::optional<UPipelineChunkPopulator> populator;observation::Counts populatorCounts;
    {CheckedScope epoch;populator.emplace(registry,nullptr,ownerLabel);populatorCounts=observation::Snapshot();}
    auto populatorSource=ReadRuntimeTextInputSource(*populator);const bool label=populatorSource.payload.supported&&populatorSource.payload.requested==populatorCounts.live&&populatorSource.requests[3]==Request(ownerLabel);
    std::optional<UPipelineChunkPopulator> copyPopulator;populator.reset();bool retired=!observation::Snapshot().live;
    UPipelineChunkPopulator original(registry,nullptr,ownerLabel);
    {CheckedScope epoch;copyPopulator.emplace(original);populatorCounts=observation::Snapshot();}
    populatorSource=ReadRuntimeTextInputSource(*copyPopulator);const bool copied=populatorSource.payload.supported&&populatorSource.payload.requested==populatorCounts.live;copyPopulator.reset();
    check("R10",label&&copied&&retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks);
    report["populator"]={{"source",populatorSource.payload.requested},{"ordinary",populatorCounts.live},{"constructor",label},{"copy",copied}};

    std::unordered_map<BlockId,BlockDefinition> byId;std::unordered_map<std::string,BlockId> names;
    for(const auto &[id,name]:std::array<std::pair<BlockId,std::string>,2>{{{501,std::string(8193,'n')},{502,"short"}}}){BlockDefinition value;value.Id=id;value.Name=name;byId.emplace(id,value);names.emplace(name,id);}definitions->ReplaceAll(std::move(byId),std::move(names));registry.Reload();
    const auto name=std::string(8193,'n');const auto normal=ObserveName(registry,501,name);bool shortRetains=false;
    ReleaseNames();{CheckedScope epoch;registry.GetTypeNameById(501);const auto large=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();registry.GetTypeNameById(502);const auto smallSource=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();shortRetains=UBlockRegistry::GetThreadNameForCensus()=="short"&&smallSource.payload.supported&&smallSource.payload.requested==large.payload.requested&&smallSource.payload.requested==observation::Snapshot().live;}
    ReleaseNames();const bool nameZero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh RuntimeText source files");
    auto merge=catalog_input_family_source_fixture::Prepare(folder/"merge");registry.SetMergeRegistry(merge.root);const auto descriptor=merge.root->GetCubeDescriptors().at(0);
    const auto mergeName=ObserveName(registry,descriptor.Id,descriptor.Name);registry.SetMergeRegistry(nullptr);
    check("R11",observed("actual_definition_name",normal)&&observed("actual_merge_name",mergeName)&&shortRetains&&nameZero);

    bool refusals=true;report["TLS_refusals"]=Json::array();
    for(size_t offset=0;offset<normal["attempts"].get<size_t>();++offset){
      registry.GetTypeNameById(502);const auto before=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();bool caught=false;
      {CheckedScope epoch(offset);try{registry.GetTypeNameById(501);}catch(const std::bad_alloc &){caught=true;}}
      const auto kept=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();const bool preserve=UBlockRegistry::GetThreadNameForCensus()=="short"&&kept.payload.requested==before.payload.requested&&kept.identity==before.identity&&kept.incarnation==before.incarnation&&!observation::Snapshot().live;
      bool retry=false;{CheckedScope epoch;retry=registry.GetTypeNameById(501)==name&&UBlockRegistry::GetCallingThreadNameInputSourceSnapshot().payload.requested==observation::Snapshot().live;}
      ReleaseNames();const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
      refusals=refusals&&caught&&preserve&&retry&&zero;report["TLS_refusals"].push_back({{"offset",offset},{"caught",caught},{"preserved",preserve},{"retry",retry},{"retired",zero}});
    }
    registry.GetTypeNameById(502);const auto before=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();bool noWrite=false,zeroRequests=false;
    {CheckedScope epoch(0);noWrite=registry.GetTypeNameById(65000).empty()&&UBlockRegistry::GetThreadNameForCensus()=="short"&&UBlockRegistry::GetCallingThreadNameInputSourceSnapshot().identity==before.identity;ReleaseNames();const auto empty=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();zeroRequests=empty.payload.supported&&!empty.payload.requested&&empty.incarnation==before.incarnation&&!observation::Snapshot().attempts;}
    registry.SetMergeRegistry(merge.root);report["merge_TLS_refusals"]=Json::array();bool mergeRefusals=true;
    for(size_t offset=0;offset<mergeName["attempts"].get<size_t>();++offset){
      ReleaseNames();bool caught=false;
      {CheckedScope epoch(offset);try{registry.GetTypeNameById(descriptor.Id);}catch(const std::bad_alloc &){caught=true;}}
      const auto partial=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();
      const bool partialExact=partial.payload.supported&&partial.payload.requested==observation::Snapshot().live&&
        partial.requests[0]==Request(UBlockMergeRegistry::CallingThreadTypeNameForStorage())&&partial.requests[3]==Request(UBlockRegistry::GetThreadNameForCensus());
      const bool expectedPair=UBlockRegistry::GetThreadNameForCensus().empty()&&
        (offset==0?UBlockMergeRegistry::CallingThreadTypeNameForStorage().empty():UBlockMergeRegistry::CallingThreadTypeNameForStorage()==descriptor.Name);
      // Resume the SAME epoch for retry. The completed first copy remains
      // owned and observed;never reset or forgive its retained allocation.
      {std::lock_guard lock(observation::StateMutex);observation::State.active=true;observation::State.fail_after=SIZE_MAX;}
      const bool retry=registry.GetTypeNameById(descriptor.Id)==descriptor.Name;
      {std::lock_guard lock(observation::StateMutex);observation::State.active=false;}
      const bool retryExact=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot().payload.requested==observation::Snapshot().live;
      ReleaseCallingThreadCatalogReads();const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
      mergeRefusals=mergeRefusals&&caught&&partialExact&&expectedPair&&retry&&retryExact&&zero;
      report["merge_TLS_refusals"].push_back({{"offset",offset},{"caught",caught},{"partial_source_exact",partialExact},{"expected_pair",expectedPair},{"retry",retry},{"retry_exact",retryExact},{"retired",zero}});
    }
    registry.SetMergeRegistry(nullptr);merge.Retire();
    check("R12",normal["attempts"].get<size_t>()>0&&mergeName["attempts"].get<size_t>()==2&&refusals&&mergeRefusals&&noWrite&&zeroRequests);
    report["TLS"]={{"large_to_short_retains",shortRetains},{"nonwriting_lookup",noWrite},{"release_zero_requests",zeroRequests},{"global_key_bytes",UBlockRegistry::ThreadNameSourceGlobalInlineBytes()},{"tls_key_bytes",UBlockRegistry::ThreadNameSourceTlsInlineBytes()}};
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_RT1_FIXED_CURRENT_TEXT_SOURCE";report["failures"]=failures;report["family_qualified"]=false;
  report["remaining"]="RT2_R13_R25_AND_RT3_R26_R30";std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
}
