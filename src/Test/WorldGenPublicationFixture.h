#pragma once
#include "WorldGen/Core/WorldGenPublicationHistory.h"
#include "WorldGen/Core/CatalogInputFamilySource.h"
#include "WorldGen/Core/CatalogInputHistory.h"
#include <functional>
#include <fstream>
namespace cutum::runtime_text_nine_families_fixture
{
inline nlohmann::json CheckWorldGenPublications(const std::filesystem::path &folder,
    CatalogInputHistory::CurrentInputs inputs)
{
  using History=WorldGenPublicationHistory;
  using F=UObjectFeatureConfigStorage;
  using R=UWorldGenRefs;
  History::Sample sample;
  auto capture=[] {return CaptureWorldGenContentSnapshot();};
  const auto project=[&] {
    inputs[0]=ReadPackRegistryInputFamily(UWorldGenPack::GetInputSourceSnapshot());
    inputs[1]=ReadFeaturesRefsInputFamily(F::GetInputSourceSnapshot(),R::GetInputSourceSnapshot());
    return CatalogInputHistory::ReadObserved(inputs,std::array<CatalogHeldInput,0>{},CatalogOwnerSourceDomain{});
  };
  auto check=[](bool ok,const char *label){if (!ok) throw std::runtime_error(label);};
  const auto file=folder/"rotations.json";
  {std::ofstream stream(file);stream<<R"({"slots":{"grass":{"block_names":["grass"]}},"decoration":[{"object":"bush","biomes":["plains"]},{"object":"reed","biomes":["plains"]}]})";}
  check(F::LoadFromFile(file) && R::LoadFromFile(file),"initial sources");
  auto original=capture();
  check(!History::Read(original,sample) && !project(),"before attachment");
  {
    History history;
    {History nested;}
    auto prior=ReadFeaturesRefsInputFamily(F::GetInputSourceSnapshot(),R::GetInputSourceSnapshot());
    check(History::Read(original,sample) && !sample.oldRefs && !sample.oldFeatures,"attached");
    check(F::LoadFromFile(file),"feature rotation");
    auto mixed=capture();
    auto interim=ReadFeaturesRefsInputFamily(F::GetInputSourceSnapshot(),R::GetInputSourceSnapshot());
    check(History::Read(original,sample) && sample.oldFeatures==1 && !sample.oldRefs,"feature only");
    check(R::LoadFromFile(file),"refs rotation");
    const auto projected=project();
    const auto versions=WorldGenVersionBounds::Read();
    check(projected && versions && versions->features==2 && versions->refs==2 &&
          projected->binding.families[1].requested_heap_upper==versions->pairBytes &&
          !projected->domain.escaped_root_slots && !projected->domain.construction_root_slots &&
          !projected->binding.covered_rows && !projected->binding.runtime_history_known,
          "observed versions do not add queue credits or infer coverage");
    auto match=[&](const WorldGenContentSnapshot &snap,const CatalogInputVersionSource &expected){
      if (!History::Read(snap,sample)) return false;
      auto actual=ReadFeaturesRefsInputFamily({snap.Features,sample.features},{snap.Refs,sample.refs});
      return actual.Current().supported && actual.SameObjects(expected) &&
             actual.SameControl(expected) && actual.Stamp()==expected.Stamp();
    };
    check(match(original,prior) && match(mixed,interim) && sample.oldFeatures==1 && sample.oldRefs==1,
          "exact pair across two rotations");
    auto foreign=capture();
    foreign.Refs=std::make_shared<WorldGenRefsCatalog>();
    check(!History::Read(foreign,sample),"foreign refs");
    foreign.Features=std::make_shared<ObjectFeatureConfig>();
    foreign.Refs=R::GetSnapshot();
    check(!History::Read(foreign,sample),"foreign features");
    foreign={};
    original={};
    ReleaseCallingThreadCatalogReads();
    check(match(mixed,interim) && !sample.oldFeatures && sample.oldRefs==1,"feature pruned");
    mixed={};
    check(History::Read(capture(),sample) && !sample.oldRefs,"refs pruned");
    std::array<WorldGenContentSnapshot,History::Capacity+1> held;
    for (size_t i=0;i<held.size();++i)
    {
      held[i]=capture();
      check(F::LoadFromFile(file) && R::LoadFromFile(file) &&
            held[i].Features!=F::GetSnapshot() && held[i].Refs!=R::GetSnapshot(),"publish past capacity");
      if (i<History::Capacity)
        check(History::Read(held[i],sample) && sample.oldRefs==i+1 && sample.oldFeatures==i+1,"full range");
    }
    held={};
    check(!History::Read(capture(),sample) && !project(),"overflow remains incomplete");
  }
  check(!History::Read(capture(),sample),"after detach");
  History fresh;
  check(History::Read(capture(),sample) && !sample.oldFeatures && !sample.oldRefs,"new interval");
  using Build=WorldGenBuildLifetime;
  const auto start=Build::Read();
  check(start.Idle() && F::LoadFromFile(file) && R::LoadFromFile(file) &&
        !UWorldGenPack::LoadFromDirectory((folder/"absent-pack").string()) &&
        !start.Current() && Build::Read().revision==start.revision+6 && Build::Read().Idle(),
        "loader success and early return invalidate old boundaries");
  const auto before=Build::Read();
  try
  {
    Build first(Build::Kind::Features),second(Build::Kind::Refs),third(Build::Kind::Features);
    check(Build::Read().active==std::array<uint64_t,3>{0,2,1} && !project(),"overlapping construction");
    throw 1;
  }
  catch (int) {}
  check(!before.Current() && Build::Read().Idle() && project(),"unwind and refresh");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  auto parent=F::GetSnapshot();
  auto child=parent->Diagnostics.Snapshot();
  check(child && child->RuleCount()==2,"compiled decoration counters");
  const auto factory=sizeof(std::_Ref_count_obj2<ObjectFeatureDiagnosticCatalog>);
  const auto bytes=child->CapacityBytes()+factory;
  std::weak_ptr<const ObjectFeatureDiagnosticCatalog> watch=child;
  std::function<size_t()> callback=[child]{return child->RuleCount();};
  auto alias=callback;
  child.reset();
  check(F::LoadFromFile(file),"replace decoration rules");
  const auto attached=project();
  check(attached && !attached->binding.detached_diagnostic_bytes,"attached child already in family");
  parent.reset();
  ReleaseCallingThreadCatalogReads();
  const auto first=project();
  check(first && first->binding.detached_diagnostic_bytes==bytes && callback()==2 && alias()==2 &&
        History::Read(capture(),sample) && sample.oldFeatures==0,"child-only aliases and expired parent");
  auto second=F::GetSnapshot()->Diagnostics.Snapshot();
  check(second && second->revision!=watch.lock()->revision && F::LoadFromFile(file),"distinct revision");
  const auto both=project();
  const auto observed=WorldGenVersionBounds::Read();
  check(both && observed && observed->features==1 && observed->detachedDiagnostics==2 &&
        both->binding.detached_diagnostic_bytes==2*bytes,"two independent revisions");
  const auto bind=[&](size_t extra){
    auto b=both->binding;
    b.detached_diagnostic_bytes=extra;
    return BindCatalogOwnerProfiles(BoundCatalogOwnerSource(both->domain),b,{},1);
  };
  const auto baseline=bind(0),withChildren=bind(both->binding.detached_diagnostic_bytes);
  check(!withChildren.supported && !withChildren.overflow &&
        withChildren.requested_heap_upper==baseline.requested_heap_upper+2*bytes &&
        bind(SIZE_MAX).overflow,"single additive child term and checked overflow");
  callback={};
  check(!watch.expired(),"alias owns child");
  alias={};
  const auto one=project();
  check(watch.expired() && one && one->binding.detached_diagnostic_bytes==bytes,"first callback retired");
  second.reset();
  const auto none=project();
  check(none && !none->binding.detached_diagnostic_bytes,"last child retired");
  const auto reserve=WorldGenVersionBounds::WeakReserve(true);
  const auto perRow=sizeof(std::_Ref_count_obj2<WorldGenPack>)+sizeof(std::_Ref_count_obj2<UBiomeDefinitionRegistry>)+
      sizeof(std::_Ref_count_obj2<WorldGenBiomeMapImage>)+sizeof(std::_Ref_count_obj2<ObjectFeatureConfig>)+
      factory+sizeof(std::_Ref_count_obj2<WorldGenRefsCatalog>);
  check(reserve.supported && !reserve.overflow && reserve.requested==perRow*History::Capacity &&
        !WorldGenVersionBounds::WeakReserve(false).supported,"expired-only capacity");
  std::array<std::shared_ptr<const ObjectFeatureDiagnosticCatalog>,History::Capacity+1> children;
  for (size_t i=0;i<children.size();++i)
  {
    children[i]=F::GetSnapshot()->Diagnostics.Snapshot();
    check(F::LoadFromFile(file),"child only reload");
    const auto now=project();
    if (i<History::Capacity)
      check(now && now->binding.detached_diagnostic_bytes==(i+1)*bytes,"child capacity");
    else check(!now,"child overflow");
  }
  children={};
  check(!project(),"lost child remains incomplete");
  return {{"pairs",2},{"independent_retirement",true},{"overflow_refused",true},
          {"build_guard",true},{"build_bytes",Build::StaticBytes()},
          {"child_bytes",bytes},{"two_children",observed->detachedBytes},{"weak_reserve",reserve.requested},
          {"child_overflow",true},{"retired_bytes",none->binding.detached_diagnostic_bytes},
          {"capacity",History::Capacity},{"inline_bytes",sizeof(History)},{"observer_bytes",History::ObserverBytes()}};
#else
  throw std::runtime_error("diagnostic source factory profile unavailable");
#endif
}
}
