#include "App/Application.h"

#include "App/Core.h"
#include "Game/GameSession.h"
#include "Gui/Cache/CreatureItemIconStorage.h"
#include "Gui/Cache/InventoryIconService.h"
#include "Gui/Cache/ObjectIconCache.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiIconSource.h"
#include "Gui/Preview/ContentPreviewRenderer.h"
#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Gui/Screens/CharacterSheetScreen.h"
#include "Gui/Screens/ConsoleScreen.h"
#include "Gui/Screens/CreativePaletteScreen.h"
#include "Gui/Screens/DeathScreen.h"
#include "Gui/Screens/InGameHudScreen.h"
#include "Gui/Screens/ItemLabScreen.h"
#include "Gui/Screens/MainMenuScreen.h"
#include "Gui/Screens/PlayerWindowScreen.h"
#include "Gui/Screens/WorldGenPaletteScreen.h"
#include "Render/Items/FpViewmodelRenderer.h"
#include "Render/Items/ItemGltfTextureCache.h"
#include "Render/Engine/TextRenderer.h"
#include "World/Core/World.h"

namespace cutum
{

MainMenuStorage UApplication::InspectMainMenuStorage() const noexcept
{
  if (!GuiContext)
  {
    return {};
  }
  const auto *screen =
      dynamic_cast<const UMainMenuScreen *>(GuiContext->GetScreen());
  if (screen != MainMenuScreen)
  {
    MainMenuStorage result;
    result.present = screen || MainMenuScreen;
    return result;
  }
  if (screen)
  {
    return screen->InspectOwnedStorage(*GuiContext, GameSession.get());
  }
  MainMenuStorage result;
  result.bindings_match = true;
  result.supported = true;
  return result;
}

InGameHudStorage UApplication::InspectHudStorage() const noexcept
{
  if (Overlays.Hud() && GuiContext)
  {
    return Overlays.Hud()->InspectOwnedStorage(*GuiContext, GameSession.get(),
                                               IconSource.get());
  }
  InGameHudStorage result;
  result.present = bool(Overlays.Hud());
  result.bindings_match = !Overlays.Hud();
  result.supported = !Overlays.Hud();
  return result;
}

ConsoleStorage UApplication::InspectConsoleStorage() const noexcept
{
  if (Overlays.Console() && GuiContext)
  {
    return Overlays.Console()->InspectOwnedStorage(
        *GuiContext, GameSession.get(), Overlays.Popup());
  }
  ConsoleStorage result;
  result.present = bool(Overlays.Console()) || bool(Overlays.Popup());
  result.bindings_match = !result.present;
  result.supported = !result.present;
  return result;
}

DeathScreenStorage UApplication::InspectDeathScreenStorage() const noexcept
{
  const bool open = Overlays.IsOpen(OverlayId::Death);
  if (Overlays.Death() && GuiContext)
  {
    auto out = Overlays.Death()->InspectOwnedStorage(*GuiContext, *this);
    out.bindings_match &= out.visible == open;
    out.supported &= out.bindings_match;
    return out;
  }
  DeathScreenStorage out;
  out.present = bool(Overlays.Death());
  out.bindings_match = !out.present && !open;
  out.supported = out.bindings_match;
  return out;
}

PlayerWindowStorage UApplication::InspectPlayerWindowStorage() const noexcept
{
  if (Overlays.PlayerWindow() && GuiContext)
  {
    return Overlays.PlayerWindow()->InspectOwnedStorage(
        *GuiContext, GameSession.get(), Overlays.CharacterSheet(),
        Overlays.Palette(), IconSource.get());
  }
  PlayerWindowStorage out;
  out.present =
      Overlays.PlayerWindow() || Overlays.CharacterSheet() || Overlays.Palette();
  out.bindings_match = !out.present;
  out.supported = out.bindings_match;
  return out;
}

PaletteGridStorage UApplication::InspectPaletteGridStorage() const noexcept
{
  if (Overlays.Palette() && GameSession)
  {
    return Overlays.Palette()->InspectGridStorage(
        GameSession->GetContentCatalog(), *GameSession);
  }
  PaletteGridStorage out;
  out.supported = !Overlays.Palette();
  return out;
}

WorldGenPaletteStorage UApplication::InspectWorldGenPaletteStorage() const noexcept
{
  const bool open = Overlays.IsOpen(OverlayId::WorldGen);
  if (Overlays.WorldGen() && GuiContext && GameSession)
  {
    auto out = Overlays.WorldGen()->InspectOwnedStorage(
        *GuiContext, Overlays.WorldGenVm(), &GameSession->GetContentCatalog(),
        IconSource.get(), ContentPreviewRenderer.get());
    out.bindingsMatch &=
        out.visible == open && Overlays.WorldGenVm()->GetWorld() == World.get();
    out.supported &= out.bindingsMatch;
    return out;
  }
  WorldGenPaletteStorage out;
  out.present = bool(Overlays.WorldGen());
  out.bindingsMatch = !out.present && !open;
  out.supported = out.bindingsMatch;
  return out;
}

ContentPreviewRendererStorage
UApplication::InspectContentPreviewStorage() const noexcept
{
  if (ContentPreviewRenderer && Core)
  {
    return ContentPreviewRenderer->InspectOwnedStorage(
        Core->GetObjectLibrary().get(), Core->GetTextureCubeStorage().get(),
        BlockDefinitions.get(), ShaderManager.get(),
        CreaturePreviewRenderer.get());
  }
  ContentPreviewRendererStorage out;
  out.present = bool(ContentPreviewRenderer);
  out.bindingsMatch = !out.present;
  out.supported = out.bindingsMatch;
  return out;
}

ObjectIconStorage UApplication::InspectObjectIconStorage() const noexcept
{
  if (IconSource && Core)
  {
    return IconSource->InspectObjectIconStorage(
        Core->GetObjectLibrary().get(), Core->GetTextureCubeStorage().get(),
        BlockDefinitions.get(), ShaderManager.get());
  }
  ObjectIconStorage out;
  out.bindingsMatch = !IconSource;
  out.supported = out.bindingsMatch;
  return out;
}

InventoryIconStorage UApplication::InspectInventoryIconStorage() const noexcept
{
  if (IconSource)
  {
    return IconSource->InspectInventoryIconStorage();
  }
  InventoryIconStorage out;
  out.bindingsMatch = out.supported = true;
  return out;
}

void UApplication::InspectRenderImages(RenderImageCensus &out) const
{
  if (TextRenderer)
  {
    TextRenderer->InspectRenderImages(out);
  }
  if (CreaturePreviewRenderer)
  {
    CreaturePreviewRenderer->InspectRenderImages(out);
  }
  if (ContentPreviewRenderer)
  {
    ContentPreviewRenderer->InspectRenderImages(out);
  }
  if (const auto *lab =
          dynamic_cast<const UItemLabScreen *>(GuiContext->GetScreen()))
  {
    lab->InspectRenderImages(out);
  }
  if (IconSource)
  {
    IconSource->InspectRenderImages(out);
  }
  ItemGltfTextureCache::InspectRenderImages(out);
}

void UApplication::InspectGuiGpuBuffers(TerrainGpuBufferCensus &out) const
{
  GuiContext->InspectGpuBuffers(out);
  if (TextRenderer)
  {
    TextRenderer->InspectGpuBuffers(out);
  }
}

void UApplication::InspectPreviewGpuBuffers(TerrainGpuBufferCensus &out) const
{
  if (CreaturePreviewRenderer)
  {
    CreaturePreviewRenderer->InspectGpuBuffers(out);
  }
  if (ContentPreviewRenderer)
  {
    ContentPreviewRenderer->InspectGpuBuffers(out);
  }
  if (IconSource)
  {
    IconSource->InspectPreviewGpuBuffers(out);
  }
  if (const auto *lab =
          dynamic_cast<const UItemLabScreen *>(GuiContext->GetScreen()))
  {
    lab->InspectGpuBuffers(out);
  }
}

void UApplication::InspectIconReadbackGpuBuffers(
    TerrainGpuBufferCensus &out) const
{
  if (IconSource)
  {
    IconSource->InspectIconReadbackGpuBuffers(out);
  }
}

void UApplication::InspectActorGpuBuffers(TerrainGpuBufferCensus &out) const
{
  if (auto *fp = FpViewmodel.GetRenderer())
  {
    fp->InspectActorGpuBuffers(out);
  }
}

void UApplication::InspectVisualAssets(VisualAssetCensus &census) const
{
  if (CreaturePreviewRenderer)
  {
    CreaturePreviewRenderer->InspectVisualAssets(census);
  }
  if (ContentPreviewRenderer)
  {
    ContentPreviewRenderer->InspectVisualAssets(census,
                                                CreaturePreviewRenderer.get());
  }
  if (auto *fp = FpViewmodel.GetRenderer())
  {
    fp->InspectVisualAssets(census);
  }
  if (Overlays.ItemLab())
  {
    Overlays.ItemLab()->InspectVisualAssets(census);
  }
}

CreatureItemIconStorage
UApplication::InspectCreatureItemIconStorage() const noexcept
{
  return UGuiIconSource::InspectCreatureItemIconStorage(
      IconSource.get(), ContentPreviewRenderer.get(), CreaturePreviewRenderer,
      World ? World->GetCreatureDefinitionStorage().get() : nullptr,
      World ? World->GetSkinDefinitionStorage().get() : nullptr,
      Core ? Core->GetCreatureTextureStorage().get() : nullptr,
      Core ? Core->GetItemDefinitionStorage().get() : nullptr,
      ShaderManager.get());
}

} // namespace cutum
