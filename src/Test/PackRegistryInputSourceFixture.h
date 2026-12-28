#pragma once
#include "Test/ManagedFilesFamilyQualificationFixture.h"
#include "Test/StbiAllocationFixture.h"
#include "Diagnostics/MemoryAccounting/PackRegistryRetainedSource.h"
namespace cutum::pack_registry_input_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;namespace prior=catalog_input_family_source_fixture;
using Publication=CatalogInputSourcePublication<WorldGenPack>;
inline void WriteInput(const fs::path &path,const Json &data)
{fs::create_directories(path.parent_path());std::ofstream file(path);file<<data.dump();file.close();if(!file)throw std::runtime_error("write pack source input");}
inline void MakeInput(const fs::path &root,bool old)
{
  WriteInput(root/"pack.json",{{"id",old?"old_composition":"new_composition"},{"biome_mode","image"},{"biome_map_image",old?"map.ppm":"map.png"}});
  WriteInput(root/"pipeline.json",{{"stages",Json::array({"caves","ores"})}});WriteInput(root/"height.json",{{"overworld",{{"sea_bias",0.37f}}}});
  WriteInput(root/"climate.json",{{"temperature",{{"scale",0.12f}}}});WriteInput(root/"ores.json",{{"ores",Json::array({{{"slot","test_ore"},{"y_peak",23}}})}});
  WriteInput(root/"caves.json",{{"max_depth_below_surface",71}});WriteInput(root/"aquifers.json",{{"cell_size_x",21}});WriteInput(root/"ravines.json",{{"rarity",17}});WriteInput(root/"valleys.json",{{"max_depth",27}});WriteInput(root/"lakes.json",{{"cell_size",48}});
  for(bool cave:{false,true})WriteInput(root/"biomes"/(cave?"cave.json":"surface.json"),{{"id",cave?"composition_cave":"composition_surface"},{"schema_version",2},{"domain",cave?"cave":"surface"},{"climate",{{"temperature",Json::array({0.2f,0.8f})}}},{"palette",{{"surface",std::string(257,'s')}}},{"sub_biomes",{{"woodland",{{"subsurface",std::string(129,'u')}}}}}});
  if(old){std::ofstream file(root/"map.ppm",std::ios::binary);file<<"P6\n2 2\n255\n";const unsigned char rgb[]={0x2d,0x8a,0x3f,0xe8,0xd4,0x6a,0x7a,0x7a,0x7a,0xd8,0xe8,0xf0};file.write(reinterpret_cast<const char*>(rgb),sizeof(rgb));}
  else{const auto png=test::MakeStbiAllocationPng();std::ofstream file(root/"map.png",std::ios::binary);file.write(reinterpret_cast<const char*>(png.data()),png.size());}
}
inline Publication Active(){return UWorldGenPack::GetInputSourceSnapshot();}
inline bool Payload(const Publication &p,size_t biomes,size_t ores,bool image)
{
  return p.root&&p.root->Biomes.size()==biomes&&p.root->Ores.Rules.size()==ores&&p.root->BiomeRegistry&&
    bool(p.root->BiomeMapImage)==image&&p.root->BiomeMode==(image?WorldGenBiomeMode::Image:WorldGenBiomeMode::Procedural)&&p.root->Pipeline.Loaded&&p.root->Height.Loaded&&p.root->Height.SeaBias==0.37f&&
    p.root->BiomeRegistry->Size()==17+biomes&&p.root->SurfaceClimateBiomes.size()+p.root->CaveClimateBiomes.size()==biomes;
}
struct Measured {bool exact{},retired{},weak{};size_t ordinary{},decoder{},factory{},directory{},attempts{};RetainedCatalogEnvelope source;};
inline Measured Observe(const std::string &path,const std::string &reset,size_t biomes,size_t ores,bool image,bool decoderRefusal=false)
{
  auto ledger=std::make_shared<UStbiAllocationLedger>(SIZE_MAX,decoderRefusal?0:SIZE_MAX);Publication p;CatalogInputVersionSource profile;observation::Counts count;
  {UStbiAllocationScope decoder(ledger);observation::Scope epoch;if(!UWorldGenPack::LoadFromDirectory(path))throw std::runtime_error("observed pack load failed");p=Active();profile=ReadPackRegistryInputFamily(p);count=observation::Snapshot();}
  Measured m;m.source=profile.Current();m.ordinary=count.live;m.attempts=count.attempts;m.decoder=ledger->GetSnapshot().live_request_bytes;
  m.factory=sizeof(std::_Ref_count_obj2<const WorldGenPack>)+sizeof(std::_Ref_count_obj2<const UBiomeDefinitionRegistry>)+(p.root->BiomeMapImage?sizeof(std::_Ref_count_obj2<WorldGenBiomeMapImage>):0);
  StlSourceStorage directory;directory.Text(UWorldGenPack::GetActiveDirectoryForCensus());m.directory=directory.bytes.requested;
  m.exact=Payload(p,biomes,ores,image)&&m.source.supported&&!m.source.overflow&&m.source.decoder_request_bytes==m.decoder&&
    m.ordinary+m.decoder==m.source.requested_heap_upper+m.factory+m.directory&&(!decoderRefusal||ledger->GetSnapshot().refusals>0);
  p.root.reset();p.source={};if(!UWorldGenPack::LoadFromDirectory(reset))throw std::runtime_error("reset pack failed");
  m.weak=!profile.Current().supported&&observation::Snapshot().live==m.factory&&!ledger->GetSnapshot().live_request_bytes;
  profile={};const auto end=observation::Snapshot();m.retired=!end.live&&!end.blocks&&!ledger->GetSnapshot().live_allocations&&!ledger->GetSnapshot().reserved_request_bytes;
  return m;
}
inline Json Receipt(const Measured &m)
{return {{"pass",m.exact&&m.retired&&m.weak},{"source",prior::Envelope(m.source)},{"ordinary_live",m.ordinary},{"decoder_live",m.decoder},{"factory",m.factory},{"directory",m.directory},{"attempts",m.attempts},{"weak_factory_only",m.weak},{"retired",m.retired}};}
inline void Wide(const fs::path &root)
{
  MakeInput(root,false);
  fs::remove(root/"biomes/surface.json");fs::remove(root/"biomes/cave.json");
  Json ores=Json::array();for(size_t i=0;i<257;++i)ores.push_back({{"slot","ore_"+std::to_string(i)+std::string(49,'o')}});
  WriteInput(root/"ores.json",{{"ores",ores}});
  for(size_t i=0;i<129;++i){const auto name="source_biome_"+std::to_string(i)+std::string(41,'b');const auto feature=std::string(79,'f');
    WriteInput(root/"biomes"/(std::to_string(i)+".json"),{{"id",name},{"schema_version",2},{"domain",i%2?"cave":"surface"},{"climate",{{"temperature",Json::array({0.2f,0.8f})}}},
      {"palette",{{"surface",std::string(257,'s')},{"subsurface",std::string(129,'u')},{"surface_v3",std::string(81,'v')},{"subsurface_v3",std::string(85,'w')}}},
      {"features",{{"vegetation",{{feature,2.0f}}},{"decoration",{{feature,3.0f}}}}},{"sub_biomes",{{std::string(49,'k'),{{"subsurface",std::string(93,'q')}}}}}});}
}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","pack-registry-input-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const auto initial=Active();const auto initialSource=ReadPackRegistryInputFamily(initial);const bool defaultKnown=initialSource.Current().supported&&initial.root->Biomes.empty()&&initial.root->BiomeRegistry->Size()==17;
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!fs::create_directory(folder))throw std::runtime_error("fresh PackRegistry root required");
    MakeInput(folder/"normal",true);MakeInput(folder/"next",false);WriteInput(folder/"reset/pack.json",{{"id","source_reset"}});
    const auto normal=(folder/"normal").string(),next=(folder/"next").string(),reset=(folder/"reset").string();
    if(!UWorldGenPack::LoadFromDirectory(normal))throw std::runtime_error("ordinary source load failed");auto p=Active();
    check(Payload(p,2,1,true)&&p.root->Id=="old_composition"&&p.root->BiomeMapImage->ByteCount()==12&&p.root->BiomeMapImage->Data()[0]==0x2d,"ordinary pack directory publication preserves authored semantics");
    if(!UWorldGenPack::LoadFromDirectory(normal))throw std::runtime_error("repeat source load failed");p=Active();
    check(Payload(p,2,1,true)&&p.root->Id=="old_composition","repeated ordinary pack publication preserves authored semantics");
    auto profile=ReadPackRegistryInputFamily(p);const auto source=profile.Current();
    UBlockingWorkPump::Clear();auto m=prior::Prepare(folder/"merge");VisualLoaderSource visual(VisualLoaderKind::Rigid);auto document=visual.ReadManagedDocument(folder/"normal/pack.json",CatalogJsonKind::Pack);
    CatalogSourcedInputProfiles selected;selected.Add(CatalogInputFamily::BlockMerge,ReadBlockMergeInputFamily(m.root));selected.Add(CatalogInputFamily::FeaturesRefs,ReadFeaturesRefsInputFamily(UObjectFeatureConfigStorage::GetInputSourceSnapshot(),UWorldGenRefs::GetInputSourceSnapshot()));
    selected.Add(CatalogInputFamily::ManagedFiles,ReadManagedFilesInputFamily(document,CatalogJsonKind::Pack));if(source.supported)selected.Add(CatalogInputFamily::PackRegistry,profile);
    check(source.supported&&!source.overflow&&profile.InputFamily()==CatalogInputFamily::PackRegistry&&selected.CurrentFamilies()==39,"actual same-call pack registry and image births supply PackRegistry bit1");
    report["normal_source"]=prior::Envelope(source);report["pack_source_bit"]=source.supported?1:0;report["combined_actual_mask"]=selected.CurrentFamilies();
    if(source.supported&&!source.overflow)
    {
      bool retired=true;const auto measured=Observe(normal,reset,2,1,true);retired=retired&&measured.retired;
      check(measured.exact&&measured.weak,"retained ordinary data and decoder once plus actual factory and directory terms equal live requests");report["constructed"]=Receipt(measured);
      check(defaultKnown,"initial empty pack and builtin registry have a known source");
      bool registryExact=true;size_t enabled=0,disabled=0;
      for(int pass=0;pass<2;++pass){std::shared_ptr<const UBiomeDefinitionRegistry> registry;NameStorageEnvelope body;observation::Counts count;
        {observation::Scope epoch;std::vector<BiomeKey> keys;keys.reserve(257);for(size_t i=0;i<17;++i)keys.push_back("registry_"+std::to_string(i%4)+std::string(41,'k'));
          registry=std::make_shared<const UBiomeDefinitionRegistry>(std::move(keys),pass==0?&body:nullptr);count=observation::Snapshot();}
        if(pass==0){enabled=count.attempts;registryExact=registryExact&&body.supported&&body.requested+sizeof(std::_Ref_count_obj2<const UBiomeDefinitionRegistry>)==count.live&&registry->Size()==4;}
        else disabled=count.attempts;registry.reset();const auto end=observation::Snapshot();retired=retired&&!end.live&&!end.blocks;}
      check(registryExact&&enabled==disabled,"actual registry constructor declares unique key capacities without extra requests");report["registry_constructor"]={{"exact",registryExact},{"enabled_requests",enabled},{"disabled_requests",disabled}};
      if(!UWorldGenPack::LoadFromDirectory(next))throw std::runtime_error("next source load failed");auto newer=Active();auto newerProfile=ReadPackRegistryInputFamily(newer);
      check(profile.Current().supported&&newerProfile.Current().supported&&Payload(p,2,1,true)&&Payload(newer,2,1,true)&&p.root->BiomeRegistry!=newer.root->BiomeRegistry&&p.root->BiomeMapImage!=newer.root->BiomeMapImage&&p.root->BiomeMapImage->ByteCount()==12&&newer.root->BiomeMapImage->ByteCount()==64*64*3,"old and new pack registry and image versions keep independent valid sources");
      CatalogSourcedInputProfiles aliases;aliases.Add(CatalogInputFamily::PackRegistry,profile);const bool alias=aliases.Add(CatalogInputFamily::PackRegistry,profile)==CatalogSourcedInputProfiles::Result::Alias&&aliases.CurrentFamilies()==1;
      CatalogSourcedInputProfiles wrongFamily;const bool wrong=wrongFamily.Add(CatalogInputFamily::ManagedFiles,profile)==CatalogSourcedInputProfiles::Result::Rejected&&wrongFamily.CurrentFamilies()==0;
      check(alias&&wrong,"exact aliases deduplicate and wrong expected family refuses");
      auto copy=p;copy.root=std::make_shared<WorldGenPack>(*p.root);auto swapped=p;swapped.source=newer.source;auto control=p;control.root=std::shared_ptr<const WorldGenPack>(p.root.get(),[](const WorldGenPack*){});auto wrongStamp=profile.Stamp();++wrongStamp.revision;
      const bool noCopy=!ReadPackRegistryInputFamily(copy).Current().supported,noSwap=!ReadPackRegistryInputFamily(swapped).Current().supported,noControl=!ReadPackRegistryInputFamily(control).Current().supported,noVersion=!profile.Current(wrongStamp).supported;
      check(noCopy&&noSwap&&noControl&&noVersion,"unfed copies swapped birth records wrong controls and versions refuse");report["identity_controls"]={{"unfed_copy",noCopy},{"swapped_record",noSwap},{"wrong_control",noControl},{"wrong_version",noVersion}};
      const auto before=Active();const auto beforeDirectory=UWorldGenPack::GetActiveDirectoryForCensus();bool refused=false;observation::Counts denial;
      {observation::Scope epoch(measured.attempts?measured.attempts-1:0);try{(void)UWorldGenPack::LoadFromDirectory(normal);}catch(const std::bad_alloc&){refused=true;}denial=observation::Snapshot();}
      const auto after=Active();const bool preserved=before.root==after.root&&ReadPackRegistryInputFamily(after).Current().supported&&UWorldGenPack::GetActiveDirectoryForCensus()==beforeDirectory;
      const auto endDenied=observation::Snapshot();retired=retired&&!endDenied.live&&!endDenied.blocks;
      const auto retried=Observe(normal,reset,2,1,true);retired=retired&&retried.retired;
      const bool refusedGood=measured.attempts>0&&refused&&denial.refusals==1&&preserved&&!endDenied.live&&!endDenied.blocks&&retried.exact&&retried.attempts==measured.attempts;
      check(refusedGood,"real final pack allocation refusal preserves prior publication and exact retry");report["refusal"]={{"baseline_requests",measured.attempts},{"offset",measured.attempts?measured.attempts-1:0},{"passed",refusedGood},{"active_preserved",preserved},{"retry",retried.exact}};
      const auto fallback=Observe(normal,reset,2,1,false,true);retired=retired&&fallback.retired;
      check(fallback.exact&&fallback.source.decoder_request_bytes==0,"decoder refusal preserves original procedural fallback with zero retained decoder bytes");report["fallback"]=Receipt(fallback);
      MakeInput(folder/"partial",true);WriteInput(folder/"partial/ores.json",{{"ores",Json::array({{{"slot",std::string(137,'o')}},{{"slot",42}}})}});
      const auto partial=Observe((folder/"partial").string(),reset,2,1,true);retired=retired&&partial.retired;
      check(partial.exact,"partial optional ore parsing retains an exact current source");report["partial"]=Receipt(partial);
      Wide(folder/"wide");const auto wide=Observe((folder/"wide").string(),reset,129,257,true);retired=retired&&wide.retired;
      check(wide.exact,"wide biome and ore growth plus duplicate feature keys retain actual capacities");report["wide"]=Receipt(wide);
      observation::Counts metadata;bool known=false;
      {observation::Scope epoch(0);const auto active=Active();auto captured=ReadPackRegistryInputFamily(active);known=captured.Current().supported&&profile.Current().supported;metadata=observation::Snapshot();}
      const auto endMetadata=observation::Snapshot();retired=retired&&!endMetadata.live&&!endMetadata.blocks;
      check(known&&!metadata.attempts,"coherent source capture and revalidation issue zero ordinary requests");report["metadata_requests"]=metadata.attempts;
      CatalogOwnerProfileBinding legacy;for(size_t i=0;i<static_cast<size_t>(CatalogOwnerRow::Count);++i)legacy.Cover(static_cast<CatalogOwnerRow>(i));for(size_t i=0;i<9;++i)legacy.Supply(static_cast<CatalogInputFamily>(i),source);legacy.runtime_history_known=true;
      const auto bound=BindSourcedCatalogOwnerProfiles(BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile()),legacy,selected,source,0);
      check(selected.CurrentFamilies()==39&&!bound.supported&&!bound.requested_heap_upper,"four actual selected input families still refuse missing five despite legacy maxima");report["binding"]={{"actual_mask",selected.CurrentFamilies()},{"all",511},{"supported",bound.supported},{"upper",bound.requested_heap_upper}};m.Retire();
      const auto overflow=ComposeBlockMergeInputPayload(SIZE_MAX,1,true,false);check(overflow.overflow&&!overflow.supported,"checked source overflow refuses without large allocation");
      check(sizeof(UBiomeDefinitionRegistry)==88&&sizeof(WorldGenBiomeMapImage)==24&&sizeof(ImmutableCatalogInputSource)==48&&sizeof(CatalogInputVersionSource)==136&&sizeof(CatalogSourcedInputProfiles)==1240&&UWorldGenPack::InputSourcePublicationInlineBytes()==144,"existing data layouts remain unchanged and new publication metadata is explicit");
      report["layout"]={{"pack",sizeof(WorldGenPack)},{"registry",sizeof(UBiomeDefinitionRegistry)},{"image",sizeof(WorldGenBiomeMapImage)},{"birth",sizeof(ImmutableCatalogInputSource)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)},{"publication_inline",UWorldGenPack::InputSourcePublicationInlineBytes()},{"additional_static",UWorldGenPack::InputSourcePublicationInlineBytes()-sizeof(std::shared_ptr<const WorldGenPack>)},{"pack_ledger",sizeof(PackRegistryRetainedSource)},{"biome_ledger",sizeof(BiomeCatalogRetainedSource)}};
      check(retired,"all isolated ordinary decoder and weak tail epochs retire every request");
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_PACK_REGISTRY_INPUT_SOURCE";
  report["scope"]="Actual PackRegistry per-typed-publication source including child registry and retained image decoder once. With accepted other3:mask39/511,4/9;A02,missing5,all18 owners/default admission/C05/C06/E12/full S0-S6 remain OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::pack_registry_input_source_fixture
