#pragma once
#include "Diagnostics/MemoryAccounting/CatalogOwnerProfileBinding.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "WorldGen/Features/ObjectFeatureConfig.h"
#include "WorldGen/Core/WorldGenRefs.h"
#include "Diagnostics/MemoryAccounting/ManagedCatalogDocument.h"
#include "WorldGen/Core/WorldGenInputState.h"
#include "Render/Textures/TextureCube.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include <array>
#include <cstdint>
#include <memory>
namespace cutum
{
struct CatalogInputSourceStamp
{
  uint64_t revision{},child_revision{};uintptr_t child_identity{};
  bool operator==(const CatalogInputSourceStamp &v) const noexcept
  {return revision==v.revision&&child_revision==v.child_revision&&child_identity==v.child_identity;}
};
struct CatalogInputSourceObservation
{
  CatalogInputSourceStamp stamp;
  RetainedCatalogEnvelope payload;
};
inline RetainedCatalogEnvelope ComposeBlockMergeInputPayload(size_t root,size_t child,bool known,bool overflow) noexcept
{
  NameStorageEnvelope n{root,known&&!overflow,overflow};NameStorageAdd(n,child);
  return {n.requested,0,n.supported&&!n.overflow,n.overflow};
}
inline RetainedCatalogEnvelope ComposeGpuPublicationInputPayload(size_t own,size_t base,size_t factories,
    size_t definitions,size_t decoder,bool known,bool overflow) noexcept
{
  NameStorageEnvelope n{own,known&&!overflow,overflow};
  NameStorageAdd(n,base);NameStorageAdd(n,factories);NameStorageAdd(n,definitions);
  return {n.requested,decoder,n.supported&&!n.overflow&&decoder<=n.requested,n.overflow};
}
class CatalogInputVersionSource;
inline CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &root);
inline CatalogInputVersionSource ReadFeaturesRefsInputFamily(const CatalogInputSourcePublication<ObjectFeatureConfig> &features,
    const CatalogInputSourcePublication<WorldGenRefsCatalog> &refs);
inline CatalogInputVersionSource ReadManagedFilesInputFamily(const std::shared_ptr<const ManagedCatalogDocument> &root,CatalogJsonKind expected);
inline CatalogInputVersionSource ReadPackRegistryInputFamily(const CatalogInputSourcePublication<WorldGenPack> &pack);
inline CatalogInputVersionSource ReadPrefabLibraryInputFamily(const std::shared_ptr<const UObjectLibrary> &root);
inline CatalogInputVersionSource ReadPrefabDefinitionInputFamily(const CatalogInputSourcePublication<WorldObjectDefinition> &definition);
inline CatalogInputVersionSource ReadWorldInputsInputFamily(const std::shared_ptr<const WorldGenInputState> &root);
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureBaseStorage> &root);
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::AtlasDecodeBatch> &root);
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::OwnedCubeAtlasPixels> &root);
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const OwnedLegacyCubeDescriptor> &root);
inline CatalogInputVersionSource ReadGpuPublicationInputFamily(const std::shared_ptr<const UTextureCubeStorage> &root);
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const ProceduralSettings> &root);
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const WorldGenContext> &root);
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UWorld> &root);
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UPipelineChunkPopulator> &root);
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UBlockRegistry> &root);

// One typed input version,not a declaration of the whole live-owner domain.
// No strong payload lease or allocation history is retained. The weak key is
// control identity only;callers keep their actual typed inputs quiescent for
// capture/validation/binding. Arbitrary invalid alias pointers are not inputs.
class CatalogInputVersionSource
{
  friend CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &);
  friend CatalogInputVersionSource ReadFeaturesRefsInputFamily(const CatalogInputSourcePublication<ObjectFeatureConfig> &,const CatalogInputSourcePublication<WorldGenRefsCatalog> &);
  friend CatalogInputVersionSource ReadManagedFilesInputFamily(const std::shared_ptr<const ManagedCatalogDocument> &,CatalogJsonKind);
  friend CatalogInputVersionSource ReadPackRegistryInputFamily(const CatalogInputSourcePublication<WorldGenPack> &);
  friend CatalogInputVersionSource ReadPrefabLibraryInputFamily(const std::shared_ptr<const UObjectLibrary> &);
  friend CatalogInputVersionSource ReadPrefabDefinitionInputFamily(const CatalogInputSourcePublication<WorldObjectDefinition> &);
  friend CatalogInputVersionSource ReadWorldInputsInputFamily(const std::shared_ptr<const WorldGenInputState> &);
  friend CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureBaseStorage> &);
  friend CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::AtlasDecodeBatch> &);
  friend CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::OwnedCubeAtlasPixels> &);
  friend CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const OwnedLegacyCubeDescriptor> &);
  friend CatalogInputVersionSource ReadGpuPublicationInputFamily(const std::shared_ptr<const UTextureCubeStorage> &);
  friend CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const ProceduralSettings> &);
  friend CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const WorldGenContext> &);
  friend CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UWorld> &);
  friend CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UPipelineChunkPopulator> &);
  friend CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UBlockRegistry> &);
  std::weak_ptr<const void> Control;
  std::weak_ptr<const void> PeerControl;
  std::weak_ptr<const void> ChildControl;
  const void *Target{};
  const void *PeerTarget{};
  CatalogInputFamily Family{CatalogInputFamily::Count};
  CatalogInputSourceObservation Captured;
  size_t ImmutableBody{};
  CatalogInputSourceObservation (*Reader)(const void *,const CatalogInputVersionSource &){};
  static CatalogInputSourceObservation ReadMerge(const void *p,const CatalogInputVersionSource &)
  {
    const auto s=static_cast<const UBlockMergeRegistry *>(p)->GetInputFamilySourceSnapshot();
    const bool child=bool(s.cache_identity);
    NameStorageEnvelope cache{s.cache.structural_heap_upper,!child||s.cache.known,s.cache.overflow};
    if(child)NameStorageAdd(cache,s.cache.pixel_heap_upper);
    CatalogInputSourceObservation out;out.stamp={s.current.generation,child?s.cache.generation:0,s.cache_identity};
    out.payload=ComposeBlockMergeInputPayload(s.current.retained_payload_upper,child?cache.requested:0,
      s.current.known&&(!child||cache.supported),s.current.overflow||(child&&cache.overflow));return out;
  }
  void CaptureBlockMerge(const std::shared_ptr<const UBlockMergeRegistry> &root)
  {
    if(!root)return;Control=root;Target=root.get();Family=CatalogInputFamily::BlockMerge;Reader=ReadMerge;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadFeatures(const void *p,const CatalogInputVersionSource &self)
  {
    const auto &root=*static_cast<const ObjectFeatureConfig *>(p);const auto diag=root.Diagnostics.Snapshot();
    NameStorageEnvelope sum{self.ImmutableBody,StlSourceStorage::SupportedProfile(),false};
    if(diag){const auto body=diag->InputSourcePayload();sum.supported=sum.supported&&body.supported;sum.overflow=sum.overflow||body.overflow;NameStorageAdd(sum,body.requested);}
    return {{1,diag?diag->revision:0,reinterpret_cast<uintptr_t>(diag.get())},{sum.requested,0,sum.supported&&!sum.overflow,sum.overflow}};
  }
  void CaptureFeaturesRefs(const CatalogInputSourcePublication<ObjectFeatureConfig> &features,const CatalogInputSourcePublication<WorldGenRefsCatalog> &refs)
  {
    auto a=features.source.ReadFor(features.root,ImmutableCatalogInputSource::Kind::Features);
    const auto b=refs.source.ReadFor(refs.root,ImmutableCatalogInputSource::Kind::Refs);
    a.supported=a.supported&&b.supported;a.overflow=a.overflow||b.overflow;NameStorageAdd(a,b.requested);if(!a.supported||a.overflow)return;
    Control=features.root;Target=features.root.get();PeerControl=refs.root;PeerTarget=refs.root.get();ImmutableBody=a.requested;
    ChildControl=features.root->Diagnostics.Snapshot(); // Keep weak child identity distinct until this version retires.
    Family=CatalogInputFamily::FeaturesRefs;Reader=ReadFeatures;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadManaged(const void *p,const CatalogInputVersionSource &)
  {
    const auto &root=*static_cast<const ManagedCatalogDocument *>(p);const auto n=root.Payload();
    return {{1,static_cast<uint64_t>(root.InputKind())+1,0},{n.requested,0,n.supported&&!n.overflow,n.overflow}};
  }
  void CaptureManaged(const std::shared_ptr<const ManagedCatalogDocument> &root,CatalogJsonKind expected)
  {
    if(!root)return;const auto body=root->InputSource(root,expected);if(!body.supported||body.overflow)return;
    Control=root;Target=root.get();Family=CatalogInputFamily::ManagedFiles;Reader=ReadManaged;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadPack(const void *p,const CatalogInputVersionSource &self)
  {
    const auto &root=*static_cast<const WorldGenPack *>(p);const auto image=root.BiomeMapImage;
    const size_t decoder=image?image->DecodedRequestBytes():0;
    NameStorageEnvelope body{self.ImmutableBody,StlSourceStorage::SupportedProfile(),false};
    body.supported=body.supported&&(!image||(image->Data()&&decoder>=image->ByteCount()&&decoder));
    // Included once in the main retained bound;the companion field identifies
    // that decoder component,it is not a second retained owner to add again.
    NameStorageAdd(body,decoder);
    return {{1,root.BiomeRegistry?1u:0u,reinterpret_cast<uintptr_t>(image.get())},{body.requested,decoder,body.supported&&!body.overflow,body.overflow}};
  }
  void CapturePack(const CatalogInputSourcePublication<WorldGenPack> &pack)
  {
    const auto body=pack.source.ReadFor(pack.root,ImmutableCatalogInputSource::Kind::Pack);if(!body.supported||body.overflow)return;
    Control=pack.root;Target=pack.root.get();PeerControl=pack.root->BiomeRegistry;PeerTarget=pack.root->BiomeRegistry.get();ChildControl=pack.root->BiomeMapImage;
    ImmutableBody=body.requested;Family=CatalogInputFamily::PackRegistry;Reader=ReadPack;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadLibrary(const void *p,const CatalogInputVersionSource &)
  {
    const auto s=static_cast<const UObjectLibrary*>(p)->GetInputFamilySourceSnapshot();
    return {{s.revision,0,0},{s.payload.requested,0,s.payload.supported&&!s.payload.overflow,s.payload.overflow}};
  }
  void CaptureLibrary(const std::shared_ptr<const UObjectLibrary> &root)
  {if(!root)return;Control=root;Target=root.get();Family=CatalogInputFamily::PrefabLibrary;Reader=ReadLibrary;Captured=Reader(Target,*this);}
  static CatalogInputSourceObservation ReadDefinition(const void *,const CatalogInputVersionSource &self)
  {return {{1,0,0},{self.ImmutableBody,0,StlSourceStorage::SupportedProfile(),false}};}
  void CaptureDefinition(const CatalogInputSourcePublication<WorldObjectDefinition> &definition)
  {
    const auto body=definition.source.ReadFor(definition.root,ImmutableCatalogInputSource::Kind::Prefab);if(!body.supported||body.overflow)return;
    Control=definition.root;Target=definition.root.get();ImmutableBody=body.requested;Family=CatalogInputFamily::PrefabLibrary;Reader=ReadDefinition;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadWorldInputs(const void *p,const CatalogInputVersionSource &)
  {
    const auto s=static_cast<const WorldGenInputState*>(p)->GetInputSourceSnapshot();
    return {{s.revision,s.diagnostic_revision,s.diagnostic_identity},{s.payload.requested,0,s.payload.supported&&!s.payload.overflow,s.payload.overflow}};
  }
  void CaptureWorldInputs(const std::shared_ptr<const WorldGenInputState> &root)
  {
    if(!root)return;Control=root;Target=root.get();ChildControl=root->ResolvedFeatures().Diagnostics.Snapshot();
    Family=CatalogInputFamily::WorldInputs;Reader=ReadWorldInputs;Captured=Reader(Target,*this);
  }
  template<class T,uint64_t Kind>static CatalogInputSourceObservation ReadCpuTexture(const void *p,const CatalogInputVersionSource &)
  {
    const auto s=static_cast<const T*>(p)->GetInputSourceSnapshot();
    // The decoder component is already part of the retained payload.
    return {{s.revision,Kind,0},{s.payload.requested,s.decoder_request_bytes,
      s.payload.supported&&!s.payload.overflow&&s.revision&&s.decoder_request_bytes<=s.payload.requested,s.payload.overflow}};
  }
  template<class T,uint64_t Kind>void CaptureCpuTexture(const std::shared_ptr<const T> &root)
  {
    if(!root)return;Control=root;Target=root.get();Family=CatalogInputFamily::CpuTexture;
    Reader=ReadCpuTexture<T,Kind>;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadGpuPublication(const void *p,const CatalogInputVersionSource &self)
  {
    const auto &root=*static_cast<const UTextureCubeStorage*>(p);
    const auto own=root.GetPublicationInputSourceSnapshot();
    const auto &base=root.TextureBaseStorageInstance;
    const auto bases=base?base->GetInputSourceSnapshot():CpuTextureInputSourceSnapshot{};
    const auto catalog=root.BlockDefinitions?root.BlockDefinitions->GetCatalogSnapshot():nullptr;
    // The immutable declaration already includes its catalog factory. Read only
    // current producer metadata;never traverse maps or decoded data here.
    const size_t definitions=catalog?catalog->RetainedPublicationSourceUpper():0;
    StlSourceStorage factories;
    if(base)factories.SharedObject<UTextureBaseStorage>();
    if(root.BlockDefinitions)factories.SharedObject<UBlockDefinitionStorage>();
    const bool baseKey=base.get()==self.PeerTarget&&
      !base.owner_before(self.PeerControl)&&!self.PeerControl.owner_before(base);
    const bool childKey=!catalog.owner_before(self.ChildControl)&&!self.ChildControl.owner_before(catalog);
    const bool known=own.revision&&own.payload.supported&&factories.bytes.supported&&baseKey&&childKey&&
      (!base||(bases.revision&&bases.payload.supported))&&(!root.BlockDefinitions||(catalog&&definitions));
    const bool overflow=own.payload.overflow||factories.bytes.overflow||(base&&bases.payload.overflow);
    return {{own.revision,base?bases.revision:0,reinterpret_cast<uintptr_t>(catalog.get())},
      ComposeGpuPublicationInputPayload(own.payload.requested,base?bases.payload.requested:0,
        factories.bytes.requested,definitions,base?bases.decoder_request_bytes:0,known,overflow)};
  }
  void CaptureGpuPublication(const std::shared_ptr<const UTextureCubeStorage> &root)
  {
    if(!root)return;Control=root;Target=root.get();PeerControl=root->TextureBaseStorageInstance;
    PeerTarget=root->TextureBaseStorageInstance.get();
    if(root->BlockDefinitions)ChildControl=root->BlockDefinitions->GetCatalogSnapshot();
    Family=CatalogInputFamily::GpuPublication;Reader=ReadGpuPublication;Captured=Reader(Target,*this);
  }
  template<class T,uint64_t Kind>static CatalogInputSourceObservation ReadRuntimeText(const void *p,const CatalogInputVersionSource &self)
  {
    const auto source=ReadRuntimeTextInputSource(*static_cast<const T*>(p));
    // Three individual requests plus the exact sum validate all four fields.
    // These are storage footprint versions,not gameplay semantic versions.
    return {{Kind,source.requests[0],source.requests[1]},
      {source.payload.requested,0,source.payload.supported&&!source.payload.overflow&&source.requests[2]==self.ImmutableBody,source.payload.overflow}};
  }
  template<class T,uint64_t Kind>void CaptureRuntimeText(const std::shared_ptr<const T> &root)
  {
    if(!root)return;const auto source=ReadRuntimeTextInputSource(*root);
    Control=root;Target=root.get();ImmutableBody=source.requests[2];Family=CatalogInputFamily::RuntimeText;
    Reader=ReadRuntimeText<T,Kind>;Captured=Reader(Target,*this);
  }
  static CatalogInputSourceObservation ReadRuntimeName(const void *,const CatalogInputVersionSource &self)
  {
    // Never dereference Target:its originating thread may have retired.
    // This accessor reads LOCAL TLS only;generic Current validates its unique
    // incarnation/address against the captured stamp before accepting it.
    const auto source=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();
    return {{5,source.incarnation,source.identity},{source.payload.requested,0,
      source.payload.supported&&!source.payload.overflow&&source.incarnation&&
      source.identity==reinterpret_cast<uintptr_t>(self.Target)&&source.requests[0]==self.ImmutableBody,source.payload.overflow}};
  }
  void CaptureRuntimeName(const std::shared_ptr<const UBlockRegistry> &root)
  {
    if(!root)return;const auto source=UBlockRegistry::GetCallingThreadNameInputSourceSnapshot();
    std::shared_ptr<const void> alias(root,reinterpret_cast<const void*>(source.identity));
    Control=alias;Target=alias.get();ImmutableBody=source.requests[0];Family=CatalogInputFamily::RuntimeText;
    Reader=ReadRuntimeName;Captured=Reader(Target,*this);
  }
public:
  CatalogInputFamily InputFamily() const noexcept {return Family;}
  static bool UsesDefinitions(const UTextureCubeStorage &gpu,
                              const std::shared_ptr<UBlockDefinitionStorage> &storage) noexcept
  {
    const auto &actual=gpu.BlockDefinitions;
    return actual && storage && actual.get()==storage.get() &&
        !actual.owner_before(storage) && !storage.owner_before(actual);
  }
  const void *ObjectIdentity() const noexcept {return Target;}
  const void *PeerObjectIdentity() const noexcept {return PeerTarget;}
  bool HasPeer(const CatalogInputVersionSource &other) const noexcept
  {
    return PeerTarget && PeerTarget==other.Target && !PeerControl.expired() &&
        !PeerControl.owner_before(other.Control) && !other.Control.owner_before(PeerControl);
  }
  bool SameObjects(const CatalogInputVersionSource &other) const noexcept {return Target==other.Target&&PeerTarget==other.PeerTarget;}
  CatalogInputSourceStamp Stamp() const noexcept {return Captured.stamp;}
  bool SameControl(const CatalogInputVersionSource &other) const noexcept
  {return !Control.owner_before(other.Control)&&!other.Control.owner_before(Control)&&!PeerControl.owner_before(other.PeerControl)&&!other.PeerControl.owner_before(PeerControl)&&!ChildControl.owner_before(other.ChildControl)&&!other.ChildControl.owner_before(ChildControl);}
  bool SharesIdentity(const CatalogInputVersionSource &other) const noexcept
  {
    const auto same=[](const void *a,const std::weak_ptr<const void> &ak,const void *b,const std::weak_ptr<const void> &bk) {
      return a&&b&&(a==b||(!ak.owner_before(bk)&&!bk.owner_before(ak)));};
    return same(Target,Control,other.Target,other.Control)||same(Target,Control,other.PeerTarget,other.PeerControl)||
      same(PeerTarget,PeerControl,other.Target,other.Control)||same(PeerTarget,PeerControl,other.PeerTarget,other.PeerControl);
  }
  RetainedCatalogEnvelope Current(const CatalogInputSourceStamp &expected) const
  {
    auto owner=Control.lock();auto peer=PeerControl.lock();if(!Reader||!owner||owner.get()!=Target||!(expected==Captured.stamp)||
      (PeerTarget&&(!peer||peer.get()!=PeerTarget)))return {};
    const auto now=Reader(owner.get(),*this);
    if(!(now.stamp==Captured.stamp)||!now.payload.supported||now.payload.overflow||
      !Captured.payload.supported||Captured.payload.overflow||now.payload.requested_heap_upper!=Captured.payload.requested_heap_upper)
      return {0,0,false,now.payload.overflow||Captured.payload.overflow};
    return now.payload;
  }
  RetainedCatalogEnvelope Current() const {return Current(Captured.stamp);}
};
inline CatalogInputVersionSource ReadBlockMergeInputFamily(const std::shared_ptr<const UBlockMergeRegistry> &root)
{
  CatalogInputVersionSource out;
  out.CaptureBlockMerge(root); // Actual typed per-version source capture.
  return out;
}
inline CatalogInputVersionSource ReadFeaturesRefsInputFamily(const CatalogInputSourcePublication<ObjectFeatureConfig> &features,
    const CatalogInputSourcePublication<WorldGenRefsCatalog> &refs)
{
  CatalogInputVersionSource out;out.CaptureFeaturesRefs(features,refs);return out;
}
inline CatalogInputVersionSource ReadManagedFilesInputFamily(const std::shared_ptr<const ManagedCatalogDocument> &root,CatalogJsonKind expected)
{
  CatalogInputVersionSource out;out.CaptureManaged(root,expected);return out;
}
inline CatalogInputVersionSource ReadPackRegistryInputFamily(const CatalogInputSourcePublication<WorldGenPack> &pack)
{
  CatalogInputVersionSource out;out.CapturePack(pack);return out;
}
inline CatalogInputVersionSource ReadPrefabLibraryInputFamily(const std::shared_ptr<const UObjectLibrary> &root)
{CatalogInputVersionSource out;out.CaptureLibrary(root);return out;}
inline CatalogInputVersionSource ReadPrefabDefinitionInputFamily(const CatalogInputSourcePublication<WorldObjectDefinition> &definition)
{CatalogInputVersionSource out;out.CaptureDefinition(definition);return out;}
inline CatalogInputVersionSource ReadWorldInputsInputFamily(const std::shared_ptr<const WorldGenInputState> &root)
{CatalogInputVersionSource out;out.CaptureWorldInputs(root);return out;}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureBaseStorage> &root)
{
  CatalogInputVersionSource out;
  out.CaptureCpuTexture<UTextureBaseStorage,1>(root); // Actual typed CPU base source capture.
  return out;
}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::AtlasDecodeBatch> &root)
{CatalogInputVersionSource out;out.CaptureCpuTexture<UTextureCubeStorage::AtlasDecodeBatch,2>(root);return out;}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::OwnedCubeAtlasPixels> &root)
{CatalogInputVersionSource out;out.CaptureCpuTexture<UTextureCubeStorage::OwnedCubeAtlasPixels,3>(root);return out;}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const OwnedLegacyCubeDescriptor> &root)
{CatalogInputVersionSource out;out.CaptureCpuTexture<OwnedLegacyCubeDescriptor,4>(root);return out;}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const UTextureCubeStorage::CubeAtlasPixels> &)
{return {};}
inline CatalogInputVersionSource ReadCpuTextureInputFamily(const std::shared_ptr<const LegacyCubeDescriptor> &)
{return {};}
inline CatalogInputVersionSource ReadGpuPublicationInputFamily(const std::shared_ptr<const UTextureCubeStorage> &root)
{
  CatalogInputVersionSource out;
  out.CaptureGpuPublication(root); // Actual typed GPU publication source capture.
  return out;
}
inline CatalogInputVersionSource ReadGpuPublicationInputFamily(const std::shared_ptr<const UTextureCube> &)
{return {};}
inline CatalogInputVersionSource ReadGpuPublicationInputFamily(const std::shared_ptr<const BlockDefinitionCatalog> &)
{return {};}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const ProceduralSettings> &root)
{
  CatalogInputVersionSource out;
  out.CaptureRuntimeText<ProceduralSettings,1>(root); // Actual typed runtime settings source capture.
  return out;
}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const WorldGenContext> &root)
{CatalogInputVersionSource out;out.CaptureRuntimeText<WorldGenContext,2>(root);return out;}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UWorld> &root)
{CatalogInputVersionSource out;out.CaptureRuntimeText<UWorld,3>(root);return out;}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UPipelineChunkPopulator> &root)
{CatalogInputVersionSource out;out.CaptureRuntimeText<UPipelineChunkPopulator,4>(root);return out;}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const UBlockRegistry> &root)
{CatalogInputVersionSource out;out.CaptureRuntimeName(root);return out;}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const std::string> &)
{return {};}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const WorldGenSets> &)
{return {};}
inline CatalogInputVersionSource ReadRuntimeTextInputFamily(const std::shared_ptr<const RuntimeTextInputSourceSnapshot> &)
{return {};}

// Bounded stack metadata for one selected input version per named family.
// The producer factories establish tags;caller-supplied scalar maxima do not.
// Admission of every live root/version and object/control term is A03/A04.
class CatalogSourcedInputProfiles
{
  std::array<CatalogInputVersionSource,static_cast<size_t>(CatalogInputFamily::Count)> Profiles;
  uint64_t Members{};bool Conflict{},SourceOverflow{};
public:
  enum class Result {Added,Alias,Rejected};
  Result Add(CatalogInputFamily expected,const CatalogInputVersionSource &source)
  {
    const auto i=static_cast<size_t>(expected);
    const auto now=source.Current();SourceOverflow=SourceOverflow||now.overflow;
    if(i>=Profiles.size()||source.InputFamily()!=expected||!now.supported){Conflict=true;return Result::Rejected;}
    const auto bit=uint64_t{1}<<i;
    if(Members&bit){const auto &old=Profiles[i];
      if(old.SameObjects(source)&&old.SameControl(source)&&old.Stamp()==source.Stamp()&&old.Current().supported)
        return Result::Alias;
      Conflict=true;return Result::Rejected;}
    for(size_t j=0;j<Profiles.size();++j)if((Members&(uint64_t{1}<<j))&&
      Profiles[j].SharesIdentity(source)){Conflict=true;return Result::Rejected;}
    Profiles[i]=source;Members|=bit;return Result::Added;
  }
  uint64_t CurrentFamilies() const
  {
    if(Conflict)return 0;uint64_t out=0;
    for(size_t i=0;i<Profiles.size();++i)if((Members&(uint64_t{1}<<i))&&Profiles[i].Current().supported)out|=uint64_t{1}<<i;
    return out;
  }
  bool SupplyCurrent(CatalogOwnerProfileBinding &binding,bool *overflow=nullptr) const
  {
    binding.supplied_families=0;binding.families={};if(overflow)*overflow=SourceOverflow;if(Conflict)return false;
    for(size_t i=0;i<Profiles.size();++i)if(Members&(uint64_t{1}<<i)){
      const auto now=Profiles[i].Current();if(overflow)*overflow=*overflow||now.overflow;if(!now.supported||now.overflow)return false;
      binding.Supply(static_cast<CatalogInputFamily>(i),now);}
    return binding.supplied_families==CatalogOwnerProfileBinding::AllFamilies;
  }
};
inline CatalogCandidateEnvelope BindSourcedCatalogOwnerProfiles(const CatalogOwnerSourceEnvelope &counts,
    const CatalogOwnerProfileBinding &owner_rows,const CatalogSourcedInputProfiles &inputs,
    const RetainedCatalogEnvelope &actual_union,size_t new_source_requests,
    bool new_source_supported=true,bool new_source_overflow=false)
{
  auto binding=owner_rows;
  bool overflow=false;
  if(!inputs.SupplyCurrent(binding,&overflow))return {0,0,false,overflow||new_source_overflow};
  return BindCatalogOwnerProfiles(counts,binding,actual_union,new_source_requests,new_source_supported,new_source_overflow);
}
} // namespace cutum
