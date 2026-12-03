#pragma once
#include "Test/CpuTextureTypedSourceFixture.h"
namespace cutum::cpu_texture_full_source_fixture
{
using Json=nlohmann::json;namespace tf=texture_construction_fixture;
inline bool AtlasOracle(const std::shared_ptr<UTextureBaseStorage> &owner,const std::vector<std::string> &stems,const std::string &fileStem,const tf::Image &gold)
{
  UTextureCubeStorage builder(owner);const auto atlas=builder.BuildOwnedCubeAtlasPixels("pipeline",stems,0);const auto &p=atlas.Get();if(p.Width!=96||p.Height!=16||p.Frames!=1||p.Rgba.size()!=96*16*4||!atlas.GetInputSourceSnapshot().payload.supported)return false;
  for(size_t face=0;face<6;++face){uint64_t hash=14695981039346656037ull;for(size_t y=0;y<16;++y)for(size_t x=0;x<16;++x)for(size_t c=0;c<4;++c){const auto v=p.Rgba[(y*96+face*16+x)*4+c];if(stems[face]==fileStem&&v!=gold.rgba[(y*16+x)*4+c])return false;hash=(hash^v)*1099511628211ull;}if(stems[face]!=fileStem&&hash!=0xfbc66fccbb979734ull)return false;}
  return true;
}
inline int Run(const char *reportPath)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","cpu-texture-full-source.v1"},{"pipeline_cases",Json::array()},{"cases",Json::array()}};size_t failures=0;
  try{
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!std::filesystem::create_directory(folder))throw std::runtime_error("fresh full CpuTexture files");UBlockingWorkPump::Clear();
    {UPlaceholderTextureCache warm(folder/"warm",16,glm::vec3(.2f));(void)warm.GetOrCreateStem("warm",0,16);}
    ResourcePackManifest pack;pack.Id="cpu_pipeline";pack.Root=folder/"pack";std::filesystem::create_directories(pack.Root/"blocks");const auto file=pack.Root/"textures"/"blocks"/"tile.png";const auto golden=tf::Pixels(16,16,33);tf::Ppm(file,golden);const auto qualified=pack.Id+"/tile";
    const std::array<std::string,6> authored{"tile","missing","tile","missing","tile","missing"};{std::ofstream stream(pack.Root/"blocks/item.json");stream<<Json{{"name","cpu_pipeline_subject"},{"id",100},{"types",Json::array({"solid"})},{"textures",authored}}.dump();}
    auto cache=std::make_shared<UPlaceholderTextureCache>(folder/"cache",16,glm::vec3(.2f));UBlockMergeRegistry merge;merge.Rebuild({pack},cache,16);const auto descriptors=merge.GetCubeDescriptors();if(descriptors.size()!=1||cache->GetEntryCount()!=3)throw std::runtime_error("actual mixed file/placeholder descriptors");const std::vector<std::string> stems(descriptors[0].Stems.begin(),descriptors[0].Stems.end());
    const auto observe=[&](const char *id,auto operation,auto oracle){std::shared_ptr<UTextureBaseStorage> owner;CatalogInputVersionSource source;observation::Counts count;bool version=true;
      {observation::Scope epoch;owner=std::make_shared<UTextureBaseStorage>();version=operation(*owner);source=ReadCpuTextureInputFamily(owner);count=observation::Snapshot();}
      const auto now=source.Current();const size_t factory=sizeof(std::_Ref_count_obj2<UTextureBaseStorage>);const bool exact=source.ObjectIdentity()==owner.get()&&now.supported&&!now.overflow&&now.requested_heap_upper+factory==count.live;const bool values=oracle(owner);owner.reset();const auto tail=observation::Snapshot().live;const bool weak=!source.Current().supported&&tail==factory;source={};const bool retired=!observation::Snapshot().live&&!observation::Snapshot().blocks;const bool pass=exact&&values&&version&&weak&&retired;if(!pass)++failures;
      report["pipeline_cases"].push_back({{"id",id},{"pass",pass},{"source",now.requested_heap_upper},{"ordinary",count.live},{"root_factory_separate",factory},{"same_owner",exact},{"complete_pixels",values},{"version",version},{"weak_factory_tail",tail},{"retired",retired}});};
    observe("P01",[&](auto &owner){owner.Register("discarded","old");merge.PopulateTextureBaseStorage(owner);return !owner.GetBaseTextures().count("discarded");},[&](const auto &owner){const auto &actual=owner->GetBaseTextures().at(qualified).GetFileName();const bool path=actual==file.string(),pixels=AtlasOracle(owner,stems,qualified,golden);report["P01_diagnostic"]={{"actual_path",actual},{"expected_path",file.string()},{"path_exact",path},{"full_atlas_pixels",pixels}};return path&&pixels;});
    observe("P02",[&](auto &owner){cache->RegisterAll(owner);return true;},[&](const auto &owner){const auto *p=owner->GetBaseTextures().at(stems[1]).GetPixelData();return p&&p->Width==16&&p->Height==16&&AtlasOracle(owner,std::vector<std::string>(6,stems[1]),qualified,golden);});
    observe("P03",[&](auto &owner){owner.Register("kept","previous");owner.Register(qualified,file.string());const auto before=owner.GetInputSourceSnapshot();merge.RegisterMissingTextureStems(owner,descriptors);return owner.GetBaseTextures().count("kept")&&owner.GetBaseTextures().at("kept").GetFileName()=="previous"&&owner.GetInputSourceSnapshot().revision!=before.revision;},[&](const auto &owner){return AtlasOracle(owner,stems,qualified,golden);});
    auto noOp=std::make_shared<UTextureBaseStorage>();merge.PopulateTextureBaseStorage(*noOp);auto profile=ReadCpuTextureInputFamily(noOp);const auto before=profile.Stamp();bool zero=false;{observation::Scope epoch(0);merge.RegisterMissingTextureStems(*noOp,descriptors);const auto after=ReadCpuTextureInputFamily(noOp);zero=after.Stamp()==before&&profile.Current().supported&&after.Current().supported&&!observation::Snapshot().attempts&&!observation::Snapshot().refusals;}
    const bool p04=zero&&AtlasOracle(noOp,stems,qualified,golden);if(!p04)++failures;report["pipeline_cases"].push_back({{"id","P04"},{"pass",p04},{"metadata_requests",0},{"same_version",zero}});
    const auto typed=output.parent_path()/(output.stem().string()+"-CP2c.json");const bool cp2=cpu_texture_typed_source_fixture::Run(typed.string().c_str())==0;report["CP2c_CP2b_CP2a_CP1_original_CPU_report"]=typed.string();if(!cp2)++failures;
    for(int i=1;i<=32;++i){const auto id=std::string("C")+(i<10?"0":"")+std::to_string(i);const bool pass=i<=27?cp2:i==28?!failures:cp2;report["cases"].push_back({{"id",id},{"status",i<=29?(pass?"PASS":"FAIL"):"PENDING_SAME_SOURCE_EXTERNAL_EVIDENCE"}});}
  }catch(const std::exception &error){++failures;report["exception"]=error.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_CPU29_GL_CANONICAL_RECEIPT_PENDING";report["failures"]=failures;report["family_qualified"]=false;report["external_required"]={"C30_complete_original_GL","C31_canonical_Release_and2consumers","C32_independent_full32_receipt_index_ledger_commit"};std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
} // namespace cutum::cpu_texture_full_source_fixture
