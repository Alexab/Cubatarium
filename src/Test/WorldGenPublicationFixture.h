#pragma once
#include "WorldGen/Core/WorldGenPublicationHistory.h"
#include "WorldGen/Core/CatalogInputFamilySource.h"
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
  {std::ofstream stream(file);stream<<R"({"slots":{"grass":{"block_names":["grass"]}}})";}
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
  return {{"pairs",2},{"independent_retirement",true},{"overflow_refused",true},
          {"capacity",History::Capacity},{"inline_bytes",sizeof(History)},{"observer_bytes",History::ObserverBytes()}};
}
}
