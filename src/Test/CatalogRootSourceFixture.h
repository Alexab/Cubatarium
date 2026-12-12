#pragma once
#include "WorldGen/Core/CatalogRootSources.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>

namespace cutum
{
inline nlohmann::json CatalogAliasControls()
{
  using Registry=UBiomeDefinitionRegistry;
  const BiomeKey name="test:retained";
  auto registry=std::make_shared<Registry>(std::vector<BiomeKey>{name});
  std::weak_ptr<const Registry> weak=registry;
  auto pack=std::make_shared<WorldGenPack>();
  pack->BiomeRegistry=registry;
  BiomeKeyRef key(std::shared_ptr<const BiomeKey>(registry,registry->Key(registry->Find(name))));
  CatalogRootSources active,missing,wrong,retained,mismatch,ambiguous;
  WorldGenContentSnapshot content;
  content.Pack=pack;
  content.Biomes=registry;
  active.Content(content);
  active.Alias(key,{weak});
  content.Biomes.reset();
  mismatch.Content(content);
  content.Pack.reset();
  missing.Content({});
  missing.Alias(key,{});
  wrong.Content({});
  wrong.Alias(BiomeKeyRef(std::shared_ptr<const BiomeKey>(registry,&name)),{weak});
  ambiguous.Library(registry);
  ambiguous.Library(std::shared_ptr<const Registry>(registry.get(),[](const Registry *){}));
  pack.reset();
  registry.reset();
  retained.Content({});
  retained.Alias(BiomeKeyRefForId(BiomeId::Plains),{});
  const bool builtin=retained.Valid() && !retained.Escaped();
  retained.Alias(key,{weak});
  retained.Alias(key,{weak});
  const bool once=retained.Valid() && retained.Escaped()==1 && !weak.expired();
  key={};
  return {{"builtin",builtin},{"active_once",active.Valid() && !active.Escaped()},
      {"missing_rejected",!missing.Valid()},{"wrong_rejected",!wrong.Valid()},
      {"ambiguous_rejected",!ambiguous.Valid()},{"mismatch_rejected",!mismatch.Valid()},
      {"retained_once",once},{"released",weak.expired()}};
}

template<class Core,class App,class Launcher>
void WriteCatalogRootSources(const Core &core,const App &app,const Launcher &launcher,
    const char *entrypoint,const char *phase)
{
  const auto *dir=std::getenv("CUBA_CATALOG_ROOT_SOURCE");
  if (!dir || !*dir) return;
  CatalogRootSources roots;
  roots.Content(CaptureWorldGenContentSnapshot());
  roots.Core(&core);
  roots.Application(&app);
  const auto visit=[&] {
    roots.World(launcher.world.get());
    roots.Geometry(launcher.geometry.get());
    roots.BlockStorage(launcher.blocks,"launcher");
    roots.TextureBases(launcher.bases);
    roots.TextureCubes(launcher.cubes);
    roots.Library(launcher.objects);
  };
  visit();
  const auto resources=roots.Resources(),worlds=roots.Worlds();
  visit();
  const auto domain=roots.Domain();
  nlohmann::json report={{"phase",phase},{"entrypoint",entrypoint},{"active",roots.activeSlots},
      {"worlds",worlds},{"resources",resources},{"catalogs",roots.catalogs},
      {"stable",resources==roots.Resources() && worlds==roots.Worlds()},
      {"launcher",launcher.core && launcher.core->get()==&core && launcher.application &&
          launcher.application->get()==&app && bool(launcher.world)},
      {"valid",roots.Valid()},{"controls",CatalogAliasControls()},{"joined",bool(domain)}};
  if (domain)
  {
    report["workers"]=domain->pool_workers;
    report["member_worlds"]=domain->worlds;
    report["member_resources"]=domain->resource_roots;
    report["whole_supported"]=BoundCatalogOwnerSource(*domain).supported;
  }
  std::ofstream(std::filesystem::path(dir)/(std::string(phase)+".json"))<<report.dump(2);
}
}
