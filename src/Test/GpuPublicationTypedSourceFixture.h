#pragma once
#include "Diagnostics/MemoryAccounting/CatalogInputFamilySource.h"

namespace cutum::gpu_publication_typed_source_fixture
{
using Json=nlohmann::json;
using Store=UTextureCubeStorage;
namespace tf=texture_publication_fixture;
namespace gp1=gpu_publication_source_fixture;
template<class T>constexpr size_t Factory()
{
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  return sizeof(std::_Ref_count_obj2<T>);
#else
  return 0;
#endif
}
inline void Define(UBlockDefinitionStorage &owner,bool unsupportedClone=false)
{
  std::unordered_map<BlockId,BlockDefinition> rows;
  std::unordered_map<std::string,BlockId> names;
  auto &value=rows[101];value.Id=101;value.Name=std::string(65,'d');
  value.DisplayName=std::string(97,'v');value.Types={"solid",std::string(49,'t')};
  value.DigGroups.emplace(std::string(41,'g'),3);
  if(unsupportedClone)value.DigGroups.max_load_factor(.01f);
  names.emplace(value.Name,value.Id);owner.ReplaceAll(std::move(rows),std::move(names));
}
inline bool Sum(const Store &owner,const UTextureBaseStorage *base,const UBlockDefinitionStorage *definitions,
                const CatalogInputVersionSource &source)
{
  const auto own=owner.GetPublicationInputSourceSnapshot();
  const auto bases=base?base->GetInputSourceSnapshot():CpuTextureInputSourceSnapshot{};
  const auto catalog=definitions?definitions->GetCatalogSnapshot():nullptr;
  const auto value=source.Current();
  const auto expected=own.payload.requested+(base?bases.payload.requested+Factory<UTextureBaseStorage>():0)+
    (definitions?Factory<UBlockDefinitionStorage>()+catalog->RetainedPublicationSourceUpper():0);
  return value.supported&&!value.overflow&&value.requested_heap_upper==expected&&
    value.decoder_request_bytes==(base?bases.decoder_request_bytes:0)&&
    source.Stamp()==CatalogInputSourceStamp{own.revision,base?bases.revision:0,reinterpret_cast<uintptr_t>(catalog.get())};
}
inline Json Lifetime(int variant)
{
  std::shared_ptr<Store> owner;CatalogInputVersionSource source;observation::Counts counts;
  size_t own{},basePayload{},declaration{};bool sum=false;
  {
    observation::Scope epoch;
    auto base=std::make_shared<UTextureBaseStorage>();
    auto definitions=variant?std::make_shared<UBlockDefinitionStorage>():nullptr;
    if(variant==2)Define(*definitions);
    owner=std::make_shared<Store>(base);if(definitions)owner->SetBlockDefinitions(definitions);
    {const auto rows=tf::Author(*base,2,2,2,93,301,"lifetime_");owner->PatchDescriptors(rows);}
    source=ReadGpuPublicationInputFamily(owner);sum=Sum(*owner,base.get(),definitions.get(),source);
    own=owner->GetPublicationInputSourceSnapshot().payload.requested;
    basePayload=base->GetInputSourceSnapshot().payload.requested;
    if(definitions)declaration=definitions->GetCatalogSnapshot()->RetainedPublicationSourceUpper();
    counts=observation::Snapshot();
  }
  const auto live=source.Current();
  const bool exact=sum&&live.requested_heap_upper+Factory<Store>()==counts.live;
  // GL cleanup stays on the context thread. Destruction below changes only
  // strong ownership;the published CPU metadata is intentionally unchanged.
  bool glRetired=true;
  for(const auto &row:owner->GetTextures()){
    const GLuint name=row.second.GetTexture();glDeleteTextures(1,&name);glRetired=glRetired&&!glIsTexture(name);
  }
  const bool beforeRetirement=source.Current().supported;
  std::thread retire([held=std::move(owner)]()mutable{held.reset();});retire.join();
  const auto tail=observation::Snapshot().live;
  const size_t expectedTail=Factory<Store>()+Factory<UTextureBaseStorage>()+(variant?Factory<BlockDefinitionCatalog>():0);
  const bool weak=!source.Current().supported&&tail==expectedTail;
  source={};const bool zero=!observation::Snapshot().live&&!observation::Snapshot().blocks;
  return {{"variant",variant},{"pass",exact&&glRetired&&beforeRetirement&&weak&&zero},
    {"ordinary",counts.live},{"source",live.requested_heap_upper},{"own",own},{"base_payload",basePayload},
    {"definition_declared",declaration},{"root_factory_separate",Factory<Store>()},
    {"weak_tail",tail},{"expected_weak_tail",expectedTail},{"exact",exact},{"gl_retired",glRetired},{"zero",zero}};
}
inline int Run(const char *reportPath)
{
  const tf::fs::path output(reportPath);if(tf::fs::exists(output))return 2;
  Json report={{"schema","gpu-publication-typed-source-gp2.v1"},{"cases",Json::array()},{"boundary_checks",Json::array()}};
  size_t failures=0;
  const auto check=[&](const char *id,bool pass){report["cases"].push_back({{"id",id},{"pass",pass}});if(!pass)++failures;};
  try{
    auto base=std::make_shared<UTextureBaseStorage>();auto owner=std::make_shared<Store>(base);
    const auto rows=tf::Author(*base,2,2,2,93,101,"typed_");owner->PatchDescriptors(rows);
    auto source=ReadGpuPublicationInputFamily(owner);
    const bool pixels=gp1::Pixel(*owner,rows[0],2,2,93)&&gp1::Pixel(*owner,rows[1],2,2,100);
    const bool own=gp1::Exact(*owner);
    const bool known=Sum(*owner,base.get(),nullptr,source);
    for(const auto &[label,pass]:std::array<std::pair<const char*,bool>,3>{{{"native_pixels",pixels},{"own_source",own},{"typed_source",known}}})
      report["boundary_checks"].push_back({{"check",label},{"pass",pass}});
    if(!pixels||!own||!known){
      report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining"]="NOT_RUN_EXPECTED_CONTROL_BOUNDARY";
      owner->Clear();std::ofstream stream(output);stream<<report.dump(2)<<'\n';return stream?1:2;
    }
    auto independentBase=std::make_shared<UTextureBaseStorage>();auto independent=std::make_shared<Store>(independentBase);
    const auto independentSource=ReadGpuPublicationInputFamily(independent);
    CatalogSourcedInputProfiles oldFrame;oldFrame.Add(CatalogInputFamily::GpuPublication,source);
    const auto ownRevision=owner->GetPublicationInputSourceSnapshot().revision;
    base->Register(std::string(73,'b'),std::string(117,'p'));
    auto current=ReadGpuPublicationInputFamily(owner);
    const bool baseVersion=!source.Current().supported&&!oldFrame.CurrentFamilies()&&current.Stamp().child_revision!=source.Stamp().child_revision&&
      owner->GetPublicationInputSourceSnapshot().revision==ownRevision&&independentSource.Current().supported;
    check("G25",baseVersion&&Sum(*owner,base.get(),nullptr,current)&&gp1::Pixel(*owner,rows[0],2,2,93));
    report["base"]={{"version_only",baseVersion},{"base_factory_once",Factory<UTextureBaseStorage>()},{"payload",current.Current().requested_heap_upper}};

    auto definitions=std::make_shared<UBlockDefinitionStorage>();Define(*definitions);owner->SetBlockDefinitions(definitions);
    auto prior=ReadGpuPublicationInputFamily(owner);const auto catalog=definitions->GetCatalogSnapshot();
    const auto rootRevision=owner->GetPublicationInputSourceSnapshot().revision;
    const auto baseRevision=base->GetInputSourceSnapshot().revision;
    const auto publication=definitions->TryReplaceEmission(catalog,101,7);
    current=ReadGpuPublicationInputFamily(owner);
    const bool sameGeometry=SameGeometryCatalog(catalog,publication.CurrentCatalog);
    const bool childVersion=publication.Status==BlockEmissionPublicationStatus::Published&&catalog!=publication.CurrentCatalog&&
      sameGeometry&&!prior.Current().supported&&current.Current().supported&&current.Stamp().child_identity!=prior.Stamp().child_identity&&
      owner->GetPublicationInputSourceSnapshot().revision==rootRevision&&base->GetInputSourceSnapshot().revision==baseRevision;
    check("G26",childVersion&&Sum(*owner,base.get(),definitions.get(),current)&&
      publication.CurrentCatalog->ById.at(101).Lighting.Emission==7&&gp1::Pixel(*owner,rows[1],2,2,100));
    report["definitions"]={{"same_geometry_lineage",sameGeometry},{"child_version",childVersion},
      {"wrapper_factory_once",Factory<UBlockDefinitionStorage>()},{"catalog_factory_in_declaration",Factory<BlockDefinitionCatalog>()},
      {"declared",publication.CurrentCatalog->RetainedPublicationSourceUpper()},{"payload",current.Current().requested_heap_upper}};

    auto wrapper=std::make_shared<UBlockDefinitionStorage>(*definitions);const auto wrapperCatalog=wrapper->GetCatalogSnapshot();
    prior=current;owner->SetBlockDefinitions(wrapper);current=ReadGpuPublicationInputFamily(owner);
    const bool rebind=wrapperCatalog==publication.CurrentCatalog&&!prior.Current().supported&&current.Current().supported&&current.Stamp().revision!=prior.Stamp().revision;
    bool noOp=false;
    {observation::Scope epoch(0);std::shared_ptr<UBlockDefinitionStorage> alias(wrapper,wrapper.get());
      owner->SetBlockDefinitions(alias);const auto repeated=ReadGpuPublicationInputFamily(owner);
      noOp=repeated.Stamp()==current.Stamp()&&current.Current().supported&&!observation::Snapshot().attempts&&!observation::Snapshot().refusals;}
    check("G27",rebind&&noOp&&Sum(*owner,base.get(),wrapper.get(),current));
    report["wrapper"]={{"shared_catalog_rebind_invalidates",rebind},{"same_owner_noop_zero_requests",noOp}};

    std::shared_ptr<const Store> alias(owner,owner.get()),foreign(owner.get(),[](const Store*){});
    CatalogSourcedInputProfiles aliases,controls,others,wrong;
    const bool aliasOk=aliases.Add(CatalogInputFamily::GpuPublication,current)==CatalogSourcedInputProfiles::Result::Added&&
      aliases.Add(CatalogInputFamily::GpuPublication,ReadGpuPublicationInputFamily(alias))==CatalogSourcedInputProfiles::Result::Alias&&aliases.CurrentFamilies()==128;
    controls.Add(CatalogInputFamily::GpuPublication,current);others.Add(CatalogInputFamily::GpuPublication,current);
    const bool controlOk=controls.Add(CatalogInputFamily::GpuPublication,ReadGpuPublicationInputFamily(foreign))==CatalogSourcedInputProfiles::Result::Rejected&&!controls.CurrentFamilies();
    const bool otherOk=others.Add(CatalogInputFamily::GpuPublication,independentSource)==CatalogSourcedInputProfiles::Result::Rejected&&!others.CurrentFamilies();
    auto a=current.Stamp(),b=a,c=a;++a.revision;++b.child_revision;c.child_identity^=1;
    const bool wrongOk=!current.Current(a).supported&&!current.Current(b).supported&&!current.Current(c).supported&&
      wrong.Add(CatalogInputFamily::CpuTexture,current)==CatalogSourcedInputProfiles::Result::Rejected;
    auto transient=std::make_shared<Store>(std::shared_ptr<UTextureBaseStorage>{});auto expired=ReadGpuPublicationInputFamily(transient);
    const bool nullChildren=expired.Current().supported&&expired.Current().requested_heap_upper==224;
    transient.reset();const bool expiredOk=!expired.Current().supported&&!ReadGpuPublicationInputFamily(std::shared_ptr<const Store>{}).Current().supported;
    bool lifetimes=true;report["lifetimes"]=Json::array();for(int i=0;i<3;++i){auto value=Lifetime(i);lifetimes=lifetimes&&value["pass"].get<bool>();report["lifetimes"].push_back(std::move(value));}
    check("G28",aliasOk&&controlOk&&otherOk&&wrongOk&&nullChildren&&expiredOk&&lifetimes);
    report["identities"]={{"alias",aliasOk},{"control",controlOk},{"independent",otherOk},{"wrong_stamp_family",wrongOk},{"null_children",nullChildren},{"null_expired",expiredOk}};

    auto detached=std::make_shared<BlockDefinitionCatalog>(*wrapperCatalog);
    auto cube=std::make_shared<UTextureCube>(owner->GetTextures().begin()->second);
    std::shared_ptr<const UTextureCube> projection(owner,&owner->GetTextures().begin()->second);
    const bool raw=detached->RetainedPublicationSourceUpper()==0&&!ReadGpuPublicationInputFamily(std::shared_ptr<const BlockDefinitionCatalog>(detached)).Current().supported&&
      !ReadGpuPublicationInputFamily(std::shared_ptr<const UTextureCube>(cube)).Current().supported&&!ReadGpuPublicationInputFamily(projection).Current().supported&&
      !std::is_constructible_v<CatalogInputVersionSource,NameStorageEnvelope>;
    auto unfed=std::make_shared<UBlockDefinitionStorage>();Define(*unfed,true);owner->SetBlockDefinitions(unfed);
    const auto fed=ReadGpuPublicationInputFamily(owner);const bool fedKnown=fed.Current().supported;
    const auto unfedBefore=unfed->GetCatalogSnapshot();
    const auto unfedPublication=unfed->TryReplaceEmission(unfedBefore,101,3);const auto unfedSource=ReadGpuPublicationInputFamily(owner);
    CatalogSourcedInputProfiles rejected;
    const bool unknown=fedKnown&&!fed.Current().supported&&unfedPublication.Status==BlockEmissionPublicationStatus::Published&&
      !unfedPublication.CurrentCatalog->RetainedPublicationSourceUpper()&&!unfedSource.Current().supported&&
      rejected.Add(CatalogInputFamily::GpuPublication,unfedSource)==CatalogSourcedInputProfiles::Result::Rejected&&!rejected.CurrentFamilies();
    owner->SetBlockDefinitions(wrapper);current=ReadGpuPublicationInputFamily(owner);
    check("G29",raw&&unknown&&current.Current().supported&&!unfedSource.Current().supported&&gp1::Pixel(*owner,rows[0],2,2,93));
    report["unfed"]={{"raw_unknown",raw},{"published_without_declaration",unknown},{"emission",unfedPublication.CurrentCatalog?unfedPublication.CurrentCatalog->ById.at(101).Lighting.Emission:-1}};

    const auto counts=BoundCatalogOwnerSource(catalog_composition_fixture::OwnerCountProfile());
    CatalogOwnerProfileBinding supplied;for(size_t i=0;i<18;++i)supplied.Cover(static_cast<CatalogOwnerRow>(i));
    for(size_t i=0;i<9;++i)supplied.Supply(static_cast<CatalogInputFamily>(i),current.Current());supplied.runtime_history_known=true;
    bool zero=false;
    {observation::Scope epoch(0);const auto capture=ReadGpuPublicationInputFamily(owner);CatalogSourcedInputProfiles frame;
      const auto added=frame.Add(CatalogInputFamily::GpuPublication,capture),again=frame.Add(CatalogInputFamily::GpuPublication,ReadGpuPublicationInputFamily(alias));
      const auto bound=BindSourcedCatalogOwnerProfiles(counts,supplied,frame,capture.Current(),0);
      const auto overflow=BindSourcedCatalogOwnerProfiles(counts,supplied,frame,capture.Current(),SIZE_MAX,true,true);
      zero=added==CatalogSourcedInputProfiles::Result::Added&&again==CatalogSourcedInputProfiles::Result::Alias&&capture.Current().supported&&
        !bound.supported&&!bound.requested_heap_upper&&!overflow.supported&&overflow.overflow&&!observation::Snapshot().attempts&&!observation::Snapshot().refusals;}
    const auto huge=ComposeGpuPublicationInputPayload(SIZE_MAX,1,0,0,0,true,false);
    const auto invalid=ComposeGpuPublicationInputPayload(1,2,3,4,0,false,false);
    uint64_t revision=UINT64_MAX;bool overflow=false;AdvanceCpuTextureRevision(revision,overflow);
    const bool layout=sizeof(CatalogInputVersionSource)==136&&sizeof(CatalogSourcedInputProfiles)==1240;
    check("G31",zero&&huge.overflow&&!huge.supported&&!invalid.supported&&overflow&&layout);
    report["metadata"]={{"zero_requests",zero},{"checked_overflow",huge.overflow},{"profile",sizeof(CatalogInputVersionSource)},{"frame",sizeof(CatalogSourcedInputProfiles)}};
    owner->Clear();independent->Clear();
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_GP2_G25_G29_G31";report["failures"]=failures;report["family_qualified"]=false;
  report["external_required"]={"G30_actual_eight_families","GP3_G32_G36"};std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
}
