#pragma once
#include "Test/TextureConstructionFixture.h"
#include <optional>
namespace cutum::cpu_texture_base_source_fixture
{
using Json=nlohmann::json;namespace tf=texture_construction_fixture;
inline TexturePixelData Pixels(size_t capacity=8193,size_t count=16)
{TexturePixelData p;p.Width=p.Height=2;p.Rgba.reserve(capacity);p.Rgba.assign(count,93);return p;}
template<class Operation,class Oracle> Json Observe(Operation operation,Oracle oracle)
{
  std::optional<UTextureBaseStorage> root;observation::Counts count;
  {observation::Scope epoch;root.emplace();operation(*root);count=observation::Snapshot();}
  const auto source=root->GetInputSourceSnapshot();const bool exact=source.payload.supported&&!source.payload.overflow&&source.payload.requested==count.live;const bool values=oracle(*root);
  root.reset();const auto end=observation::Snapshot();const bool retired=!end.live&&!end.blocks;
  return {{"pass",exact&&values&&retired},{"source",source.payload.requested},{"live",count.live},{"values",values},{"retired",retired},{"attempts",count.attempts}};
}
inline int Run(const char *reportPath)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","cpu-texture-base-source.v1"},{"cases",Json::array()},{"observations",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool good){report["cases"].push_back({{"id",id},{"pass",good}});if(!good)++failures;};
  try{
    const std::string stem(129,'s');UTextureBaseStorage boundary;boundary.RegisterPixels(stem,Pixels());
    const auto &first=boundary.GetBaseTextures().at(stem);const bool original=first.GetName()==stem&&first.GetPixelData()&&first.GetPixelData()->Width==2&&first.GetPixelData()->Height==2&&first.GetPixelData()->Rgba==std::vector<uint8_t>(16,93);
    report["boundary_checks"]=Json::array({{{"check","ordinary_pixel_registration_fields"},{"pass",original}}});
    boundary.RegisterPixels(stem,Pixels());const auto &repeated=boundary.GetBaseTextures().at(stem);const bool same=repeated.GetName()==stem&&repeated.GetPixelData()&&repeated.GetPixelData()->Rgba==std::vector<uint8_t>(16,93);
    report["boundary_checks"].push_back({{"check","repeated_pixel_registration_fields"},{"pass",same}});const auto declared=boundary.GetInputSourceSnapshot();const bool known=declared.payload.supported&&!declared.payload.overflow;
    report["boundary_checks"].push_back({{"check","actual_pixel_row_emission_has_source"},{"pass",known}});report["source_supported"]=known;
    if(!original||!same||!known){report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining"]="NOT_RUN_EXPECTED_CONTROL_BOUNDARY";std::ofstream file(output);file<<report.dump(2)<<'\n';return 1;}
    const auto empty=Observe([](auto &){},[](const auto &s){return s.GetBaseTextures().empty();});check("C01",empty["pass"]);report["observations"].push_back({{"name","empty"},{"value",empty}});
    const std::string path(5001,'p');const auto files=Observe([&](auto &s){s.Register(stem,path);},[&](const auto &s){const auto &b=s.GetBaseTextures().at(stem);return b.GetName()==stem&&b.GetFileName()==path&&!b.HasPixelData();});check("C02",files["pass"]);report["observations"].push_back({{"name","file"},{"value",files}});
    const auto pixels=Observe([&](auto &s){s.RegisterPixels(stem,Pixels());},[&](const auto &s){const auto *p=s.GetBaseTextures().at(stem).GetPixelData();return p&&p->Rgba.capacity()>=8193&&p->Rgba==std::vector<uint8_t>(16,93);});check("C03",pixels["pass"]);report["observations"].push_back({{"name","pixels_spare"},{"value",pixels}});
    const auto replaced=Observe([&](auto &s){s.RegisterPixels(stem,Pixels(65537));s.Register(stem,path);s.RegisterPixels(stem,Pixels(513));},[&](const auto &s){const auto *p=s.GetBaseTextures().at(stem).GetPixelData();return p&&p->Rgba.capacity()==513&&p->Rgba.size()==16;});check("C04",replaced["pass"]);report["observations"].push_back({{"name","replace"},{"value",replaced}});
    bool swaps=false;{
      std::optional<UTextureBaseStorage> a,b;size_t before{},after{};bool sum=false,versions=false;
      {observation::Scope epoch;a.emplace();b.emplace();a->RegisterPixels(stem,Pixels());b->Register("file",path);const auto av=a->GetInputSourceSnapshot(),bv=b->GetInputSourceSnapshot();before=observation::Snapshot().attempts;a->Swap(*b);a->Swap(*a);b->Clear();b->Clear();after=observation::Snapshot().attempts;const auto aa=a->GetInputSourceSnapshot(),bb=b->GetInputSourceSnapshot();sum=aa.payload.supported&&bb.payload.supported&&aa.payload.requested+bb.payload.requested==observation::Snapshot().live;versions=aa.revision!=av.revision&&bb.revision!=bv.revision&&a->GetBaseTextures().count("file")&&b->GetBaseTextures().empty();}
      a.reset();b.reset();swaps=before==after&&sum&&versions&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
    }check("C05",swaps);
    bool merged=false;{
      std::optional<UTextureBaseStorage> a,b;bool sum=false,values=false;size_t requests{};
      {observation::Scope epoch;a.emplace();b.emplace();a->RegisterPixels("shared",Pixels());a->Register("kept",path);b->Register("shared",path);b->RegisterPixels("new",Pixels(513));const auto *node=&b->GetBaseTextures().at("new");const auto before=observation::Snapshot().attempts;a->MergePrepared(std::move(*b));a->MergePrepared(std::move(*a));requests=observation::Snapshot().attempts-before;const auto aa=a->GetInputSourceSnapshot(),bb=b->GetInputSourceSnapshot();sum=aa.payload.supported&&bb.payload.supported&&aa.payload.requested+bb.payload.requested==observation::Snapshot().live;values=a->GetBaseTextures().size()==3&&!a->GetBaseTextures().at("shared").HasPixelData()&&a->GetBaseTextures().at("shared").GetFileName()==path&&&a->GetBaseTextures().at("new")==node&&b->GetBaseTextures().size()==1&&b->GetBaseTextures().at("shared").GetName().empty();}
      a.reset();b.reset();merged=!requests&&sum&&values&&!observation::Snapshot().live&&!observation::Snapshot().blocks;report["merge"]={{"pass",merged},{"metadata_requests",requests},{"two_current_sources_exact",sum},{"values",values}};
    }check("C06",merged);
    UTextureBaseStorage originalStore;originalStore.RegisterPixels(stem,Pixels(65537));originalStore.Register("file",path);const auto oracle=tf::Bases(originalStore);bool copied=true;
    const auto copy=Observe([&](auto &s){s=originalStore;s=s;},[&](const auto &s){return tf::Bases(s)==oracle&&s.GetBaseTextures().at(stem).GetPixelData()->Rgba.capacity()==16;});copied=copy["pass"];
    {std::optional<UTextureBaseStorage> other;observation::Counts c;{observation::Scope epoch;other.emplace(originalStore);c=observation::Snapshot();}copied=copied&&other->GetInputSourceSnapshot().payload.requested==c.live&&tf::Bases(*other)==oracle;other.reset();copied=copied&&!observation::Snapshot().live&&!observation::Snapshot().blocks;}
    check("C07",copied&&tf::Bases(originalStore)==oracle);report["observations"].push_back({{"name","copy"},{"value",copy}});
    bool moved=false;{
      std::optional<UTextureBaseStorage> a,b,c;bool exact=false,values=false;
      {observation::Scope epoch;a.emplace();a->RegisterPixels(stem,Pixels());const auto revision=a->GetInputSourceSnapshot().revision;b.emplace(std::move(*a));c.emplace();c->Register("old",path);*c=std::move(*b);*c=std::move(*c);const auto aa=a->GetInputSourceSnapshot(),bb=b->GetInputSourceSnapshot(),cc=c->GetInputSourceSnapshot();exact=aa.payload.supported&&bb.payload.supported&&cc.payload.supported&&aa.payload.requested+bb.payload.requested+cc.payload.requested==observation::Snapshot().live;values=a->GetBaseTextures().empty()&&b->GetBaseTextures().empty()&&a->GetInputSourceSnapshot().revision!=revision&&c->GetBaseTextures().at(stem).GetPixelData()->Rgba==std::vector<uint8_t>(16,93);}
      a.reset();b.reset();c.reset();moved=exact&&values&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
    }check("C08",moved);
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!std::filesystem::create_directory(folder))throw std::runtime_error("fresh base-source files");
    {std::ofstream file(folder/"a.png");file<<"registration only";}{std::ofstream file(folder/"ignored.PNG");file<<"registration only";}
    UTextureBaseStorage loaded;loaded.Register("prior",path);loaded.Load(folder.string());const auto before=loaded.GetInputSourceSnapshot();const auto loadOracle=tf::Bases(loaded);loaded.Load((folder/"a.png").string());const auto after=loaded.GetInputSourceSnapshot();check("C09",loaded.GetBaseTextures().size()==2&&loaded.GetBaseTextures().count("a")&&after.payload.supported&&after.revision==before.revision&&after.payload.requested==before.payload.requested&&tf::Bases(loaded)==loadOracle);
    bool refusals=true;report["refusals"]=Json::array();for(int route=0;route<2;++route){auto target=std::make_unique<UTextureBaseStorage>();target->Register("old",path);const auto operation=[&]{if(route==0)target->Register(stem,path);else target->RegisterPixels(stem,Pixels());};observation::Counts baseline;
      {observation::Scope epoch;operation();baseline=observation::Snapshot();}target.reset();bool retired=!observation::Snapshot().live&&!observation::Snapshot().blocks;
      target=std::make_unique<UTextureBaseStorage>();target->Register("old",path);const auto old=tf::Bases(*target);const auto oldSource=target->GetInputSourceSnapshot();bool caught=false;{observation::Scope epoch(baseline.attempts-1);try{operation();}catch(const std::bad_alloc &){caught=true;}}
      const auto kept=target->GetInputSourceSnapshot();const bool preserved=tf::Bases(*target)==old&&kept.payload.supported&&kept.revision==oldSource.revision&&kept.payload.requested==oldSource.payload.requested;retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;
      {observation::Scope epoch;operation();}const bool retry=target->GetInputSourceSnapshot().payload.supported&&target->GetBaseTextures().count(stem);target.reset();retired=retired&&!observation::Snapshot().live&&!observation::Snapshot().blocks;const bool good=baseline.attempts>0&&caught&&preserved&&retry&&retired;refusals=refusals&&good;report["refusals"].push_back({{"route",route},{"attempts",baseline.attempts},{"offset",baseline.attempts-1},{"caught",caught},{"preserved",preserved},{"retry",bool(retry)},{"retired",retired},{"pass",good}});
    }check("C10",refusals);
    const auto originalReport=output.parent_path()/(output.stem().string()+"-original-cpu.json");const int legacy=tf::Run(originalReport.string().c_str(),true);check("C11",legacy==0);report["original_cpu_report"]=originalReport.string();
    check("C12",known);bool zero=false;{observation::Scope epoch(0);const auto s=loaded.GetInputSourceSnapshot();zero=s.payload.supported&&!observation::Snapshot().attempts;}
    check("C13",zero&&!std::is_constructible_v<UTextureBaseStorage,NameStorageEnvelope>);check("C14",sizeof(TexturePixelData)==32&&sizeof(UTextureBase)==104&&sizeof(UTextureBaseStorage)==56);
    report["layout"]={{"pixel",sizeof(TexturePixelData)},{"base",sizeof(UTextureBase)},{"storage",sizeof(UTextureBaseStorage)},{"root_factory",sizeof(std::_Ref_count_obj2<UTextureBaseStorage>)},{"inline_delta",40}};
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_CP1_BASE_REGISTRATION_SOURCE";report["failures"]=failures;report["family_qualified"]=false;report["A02"]="6/9_UNCHANGED";report["remaining_CP2_CP3_cases"]="C15-C32_PENDING";std::ofstream file(output);file<<report.dump(2)<<'\n';return !file?2:failures?1:0;
}
} // namespace cutum::cpu_texture_base_source_fixture
