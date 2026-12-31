#pragma once
#include "Diagnostics/MemoryAccounting/WorldGenPublicationHistory.h"
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"
#include "Diagnostics/MemoryAccounting/CatalogInputHistory.h"
#include <functional>
#include <fstream>
namespace cutum::runtime_text_nine_families_fixture
{
// Test-only independent traversal of the allocation shapes. The runtime
// projection receives the registry source from the original builder.
struct RegistryShape
{
  StlSourceStorage storage;
  template<class T> void Vector(const T &v) {storage.VectorBacking(v);}
  template<class T> void Map(const T &v) {storage.Hash(v);}
  void Text(const std::string &s) {storage.Text(s);}
};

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
    check(Build::Read().active==std::array<uint64_t,Build::Kinds>{0,2,1} && !project(),"overlapping construction");
    for (size_t i=3;i<Build::Kinds;++i)
    {
      Build outer(static_cast<Build::Kind>(i));
      check(!Build::Read().Idle() && Build::Read().active[i]==1,"resource construction interval");
    }
    throw 1;
  }
  catch (int) {}
  check(!before.Current() && Build::Read().Idle() && project(),"unwind and refresh");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  const auto terrain=folder/"biome-owners";
  pack_registry_input_source_fixture::MakeInput(terrain,true);
  const auto rotate=[&]{
    check(UWorldGenPack::LoadFromDirectory(terrain.string()),"biome pack rotation");
    ReleaseCallingThreadCatalogReads();
  };
  rotate();
  auto pack=UWorldGenPack::GetSnapshot();
  auto image=pack->BiomeMapImage;
  check(image && pack->BiomeRegistry,"biome children");
  auto makeKey=[](const auto &registry){
    return BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,registry->Key(registry->Find("composition_surface"))));
  };
  RegistryShape shape;
  pack->BiomeRegistry->InspectStorage(shape);
  const auto registrySize=shape.storage.bytes.requested+sizeof(std::_Ref_count_obj2<const UBiomeDefinitionRegistry>);
  const auto imageSize=image->DecodedRequestBytes()+sizeof(std::_Ref_count_obj2<WorldGenBiomeMapImage>);
  std::weak_ptr<const UBiomeDefinitionRegistry> regWatch=pack->BiomeRegistry;
  std::weak_ptr<const WorldGenBiomeMapImage> imageWatch=image;
  std::function<bool()> readKey=[key=makeKey(pack->BiomeRegistry)]{return key.Get()=="composition_surface";};
  auto copyKey=readKey;
  rotate();
  const auto together=project();
  using Bounds=WorldGenVersionBounds;
  const auto ownersTogether=Bounds::Read(&regWatch,1);
  check(ownersTogether && ownersTogether->parentAliases==1 && !ownersTogether->detachedAliases,
        "known registry under retained pack");
  {
    Bounds::RegistryRef repeated[]{regWatch,regWatch};
    auto other=UWorldGenPack::GetSnapshot()->BiomeRegistry;
    Bounds::RegistryRef wrongAddress=std::shared_ptr<const UBiomeDefinitionRegistry>(
        pack->BiomeRegistry,other.get());
    Bounds::RegistryRef unrelated=other;
    auto foreign=std::shared_ptr<const UBiomeDefinitionRegistry>(pack->BiomeRegistry.get(),[](auto *){});
    Bounds::RegistryRef wrongControl=foreign;
    check(!Bounds::Read(nullptr,1) && !Bounds::Read(repeated,2) && !Bounds::Read(&wrongAddress,1) &&
          !Bounds::Read(&unrelated,1) && !Bounds::Read(&wrongControl,1),"ambiguous registry identity");
  }
  check(ownersTogether && ownersTogether->packs==2 && ownersTogether->packTotal==2*ownersTogether->packBytes,
        "equal packs counted by publication");
  check(together && !together->binding.detached_registry_bytes && !together->binding.detached_image_bytes,
        "pack already covers children");
  pack.reset();
  const auto separated=project();
  const auto ownersSeparated=Bounds::Read(&regWatch,1);
  check(ownersSeparated && !ownersSeparated->parentAliases && ownersSeparated->detachedAliases==1,
        "registry moves to detached bytes once");
  const size_t packFactories=sizeof(std::_Ref_count_obj2<const WorldGenPack>)+
      sizeof(std::_Ref_count_obj2<const UBiomeDefinitionRegistry>)+sizeof(std::_Ref_count_obj2<WorldGenBiomeMapImage>);
  check(ownersSeparated && ownersSeparated->packs==1 &&
        ownersSeparated->packTotal==ownersSeparated->packBytes &&
        ownersTogether->factoryTotal==ownersSeparated->factoryTotal+packFactories &&
        ownersSeparated->registryBytes==registrySize && ownersSeparated->imageBytes==imageSize,
        "last pack release separates child payloads and shared factories");
  check(separated && readKey() && copyKey() && separated->binding.detached_registry_bytes==registrySize &&
        separated->binding.detached_image_bytes==imageSize && History::Read(capture(),sample) &&
        !sample.oldPacks,"aliased keys and image after release");
  auto ambiguous=separated->domain;
  ambiguous.escaped_root_slots=1;
  check(!CatalogInputHistory::ReadObserved(inputs,std::array<CatalogHeldInput,0>{},ambiguous),
        "unknown alias overlap");
  auto key2=makeKey(UWorldGenPack::GetSnapshot()->BiomeRegistry);
  rotate();
  const auto two=project();
  check(two && two->binding.detached_registry_bytes==2*registrySize &&
        two->binding.detached_image_bytes==imageSize,"two registries one image");
  const auto budget=[&](size_t reg,size_t pixels){
    auto b=two->binding;
    b.detached_registry_bytes=reg;
    b.detached_image_bytes=pixels;
    return BindCatalogOwnerProfiles(BoundCatalogOwnerSource(two->domain),b,{},1);
  };
  const auto base=budget(0,0),with=budget(2*registrySize,imageSize);
  check(!with.supported && !with.overflow && with.requested_heap_upper==base.requested_heap_upper+2*registrySize+imageSize &&
        budget(SIZE_MAX,0).overflow && budget(0,SIZE_MAX).overflow,"child terms once and checked");
  readKey={};
  check(copyKey(),"callback copy holds registry");
  copyKey={};
  const auto separate=project();
  check(regWatch.expired() && !Bounds::Read(&regWatch,1) && separate && separate->binding.detached_registry_bytes==registrySize &&
        separate->binding.detached_image_bytes==imageSize && !key2.empty(),"registry only and image only records");
  image.reset();
  const auto finalKey=project();
  check(imageWatch.expired() && finalKey && !finalKey->binding.detached_image_bytes &&
        finalKey->binding.detached_registry_bytes==registrySize,"decoder release");
  key2={};
  const auto cleared=project();
  {
    std::array<BiomeKeyRef,History::Capacity> keys{};
    std::array<Bounds::RegistryRef,History::Capacity> owners{};
    auto retain=[&](size_t i) {
      owners[i]=UWorldGenPack::GetSnapshot()->BiomeRegistry;
      keys[i]=makeKey(owners[i].lock());
      rotate();
    };
    for (size_t i=0;i<keys.size();++i) retain(i);
    auto full=[&] {
      const auto now=Bounds::Read(owners.data(),owners.size());
      return now && now->detachedRegistries==keys.size() && now->detachedAliases==keys.size() &&
          now->registryBytes==keys.size()*registrySize && !now->parentAliases;
    };
    check(full(),"registry capacity");
    keys[0]={};
    check(owners[0].expired() && !Bounds::Read(owners.data(),owners.size()),"stale registry after release");
    retain(0);
    check(full(),"registry capacity reused after release");
    keys={};
    const auto empty=Bounds::Read();
    check(empty && !empty->detachedRegistries && !empty->registryBytes,"all registry aliases retired");
  }
  check(cleared && !cleared->binding.detached_registry_bytes && !cleared->binding.detached_image_bytes &&
        !cleared->binding.runtime_history_known && !cleared->binding.covered_rows,"biome retirement");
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
          {"registry_aliases",{ownersTogether->parentAliases,ownersSeparated->detachedAliases,History::Capacity}},
          {"live_pack_bytes",ownersTogether->packTotal},{"remaining_pack_bytes",ownersSeparated->packTotal},
          {"pack_factories",packFactories},{"factory_delta",ownersTogether->factoryTotal-ownersSeparated->factoryTotal},
          {"registry_bytes",registrySize},{"image_bytes",imageSize},{"joint_delta",with.requested_heap_upper-base.requested_heap_upper},
          {"registry_source_static",PackPublicationHistory::RegistrySourceBytes()},{"biomes_retired",true},
          {"build_guard",true},{"build_bytes",Build::StaticBytes()},
          {"child_bytes",bytes},{"two_children",observed->detachedBytes},{"weak_reserve",reserve.requested},
          {"child_overflow",true},{"retired_bytes",none->binding.detached_diagnostic_bytes},
          {"capacity",History::Capacity},{"inline_bytes",sizeof(History)},{"observer_bytes",History::ObserverBytes()}};
#else
  throw std::runtime_error("diagnostic source factory profile unavailable");
#endif
}
}
