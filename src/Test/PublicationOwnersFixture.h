#pragma once
#include "Diagnostics/MemoryAccounting/CatalogRootSources.h"
#include "Test/OrdinaryNewObservation.h"
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace cutum
{
inline int TestPublicationOwners(const std::filesystem::path &path)
{
  namespace fs=std::filesystem;
  using Roots=CatalogRootSources;
  if (fs::exists(path)) return 2;
  nlohmann::json result;
  try
  {
    auto check=[](bool pass,const char *label){if (!pass) throw std::runtime_error(label);};
    const auto dir=path.parent_path()/path.stem();
    check(fs::create_directory(dir),"fresh cache directory");
    auto cache=[&](const char *name){
      return std::make_shared<UPlaceholderTextureCache>(dir/name,16,glm::vec3(.2f),4);
    };
    auto old=cache("old"),current=cache("current");
    auto a=std::make_shared<UBlockMergeRegistry>(),b=std::make_shared<UBlockMergeRegistry>();
    auto lib=std::make_shared<UObjectLibrary>(),extra=std::make_shared<UObjectLibrary>();
    auto base=std::make_shared<UTextureBaseStorage>(),large=std::make_shared<UTextureBaseStorage>();
    auto cubes=std::make_shared<UTextureCubeStorage>(base),preview=std::make_shared<UTextureCubeStorage>(large);
    auto defs=std::make_shared<UBlockDefinitionStorage>();
    cubes->SetBlockDefinitions(defs);
    preview->SetBlockDefinitions(defs);
    large->RegisterPixels("preview",{64,64,std::vector<uint8_t>(64*64*4,7)});
    old->GetOrCreateStem("old",0,64);
    a->Rebuild({},old,16);
    const auto select=[&] {
      return Roots::Selected{ReadBlockMergeInputFamily(a),ReadPrefabLibraryInputFamily(lib),
          ReadCpuTextureInputFamily(base),ReadGpuPublicationInputFamily(cubes)};
    };
    const auto visit=[&](Roots &r) {
      r.Merge(a);r.Merge(b);r.Placeholder(old);r.Placeholder(current);
      r.TextureBases(base);r.TextureBases(large);r.TextureCubes(cubes);r.TextureCubes(preview);
      r.Library(lib);r.Library(extra);
    };
    Roots prior;
    visit(prior);
    a->Rebuild({},current,16);
    check(!prior.Publications(select()),"old merge child rejected");
    const auto selected=select();
    Roots owners;
    visit(owners);visit(owners);
    const auto readers=large.use_count();
    std::optional<Roots::PublicationBounds> bounds;
    size_t requests{};
    {
      observation::Scope deny(0);
      bounds=owners.Publications(selected);
      requests=observation::Snapshot().attempts;
    }
    check(bounds&&owners.Resources()==10&&bounds->count==std::array<size_t,4>{2,2,2,2}&&
        bounds->cacheCount==2&&!requests&&large.use_count()==readers,"distinct stable owners");
    check(bounds->cacheUpper==old->GetRetainedSourceSnapshot().Qualified()&&
        bounds->upper[0]>=bounds->cacheUpper&&bounds->upper[2]==ReadCpuTextureInputFamily(large).Current().requested_heap_upper&&
        bounds->upper[2]>selected[2].Current().requested_heap_upper&&
        bounds->upper[3]==ReadGpuPublicationInputFamily(preview).Current().requested_heap_upper&&
        bounds->upper[3]>selected[3].Current().requested_heap_upper,"distinct cache and texture maxima");
    auto missing=selected;missing[2]={};
    check(!owners.Publications(missing),"missing primary");
    auto foreign=std::shared_ptr<UTextureBaseStorage>(base.get(),[](auto*){});
    auto wrong=selected;wrong[2]=ReadCpuTextureInputFamily(foreign);
    check(!owners.Publications(wrong),"foreign control");
    old->GetOrCreateStem("late",1,16);
    check(!owners.Publications(selected),"standalone cache changed");
    Roots textures;visit(textures);
    large->Clear();
    check(!textures.Publications(selected),"secondary base changed");
    Roots children;visit(children);
    defs->ReplaceAll({},{});
    check(!children.Publications(select()),"catalog child changed");
    Roots expired;visit(expired);
    check(bool(expired.Publications(select())),"fresh versions accepted");
    extra.reset();
    check(!expired.Publications(select()),"released library rejected");
    result={{"status","PASS"},{"count",bounds->count},{"upper",bounds->upper},
        {"cache_count",bounds->cacheCount},{"cache_upper",bounds->cacheUpper},
        {"backing",bounds->backing},{"requests",requests},{"controls",true}};
  }
  catch(const std::exception &error){result={{"status","FAIL"},{"exception",error.what()}};}
  std::ofstream out(path);out<<result.dump(2);out.close();return out&&result["status"]=="PASS"?0:1;
}
}
