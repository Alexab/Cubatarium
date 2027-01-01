#include "Gui/Screens/CharacterSheetScreen.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Core/Utf8Util.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Core/GuiKeyCodes.h"
#include "Gui/Core/GuiRenderer.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Interfaces/IUGuiIconSource.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiPreviewViewport.h"
#include "Gui/Widgets/GuiScrollView.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWindow.h"
#include "Render/Textures/GlTextureOwner.h"
#include <algorithm>
#include <array>
#include <cstdio>

namespace cutum
{

UCharacterSheetScreen::UCharacterSheetScreen(
    IUCharacterStatsViewModel *stats, UCreaturePreviewRenderer *creaturePreview,
    IUGuiIconSource *icons)
    : Stats(stats), CreaturePreview(creaturePreview), Icons(icons)
{
}

UCharacterSheetScreen::~UCharacterSheetScreen()
{
  if (PreviewTexture != 0)
  {
    glDeleteTextures(1, &PreviewTexture);
    PreviewTexture = 0;
  }
}

std::string UCharacterSheetScreen::FormatBar(const char *name, float cur,
                                             float max)
{
  char buf[96];
  std::snprintf(buf, sizeof(buf), "%s: %.0f / %.0f", name, cur, max);
  return buf;
}

void UCharacterSheetScreen::SetVisible(bool visible)
{
  if (!visible && Widgets.Search)
    Widgets.Search->SetFocused(false);
  if (!visible && Stats)
    Stats->CancelDrag();
  if (visible != Visible)
    EditingAppearance = Section == 3;
  Visible = visible;
  if (Root)
    Root->SetVisible(visible);
  if (Visible)
    RefreshLabels();
}

GuiRect UCharacterSheetScreen::GetMainSlotBounds() const
{
  return Widgets.ToolSlots[0] ? Widgets.ToolSlots[0]->GetBounds() : GuiRect{};
}
GuiRect UCharacterSheetScreen::GetDropButtonBounds() const
{
  return Widgets.DropButton ? Widgets.DropButton->GetBounds() : GuiRect{};
}
GuiRect UCharacterSheetScreen::GetDeleteButtonBounds() const
{
  return Widgets.DeleteButton ? Widgets.DeleteButton->GetBounds() : GuiRect{};
}
void UCharacterSheetScreen::Toggle() { SetVisible(!Visible); }

bool UCharacterSheetScreen::IsSearchFocused() const
{
  return Widgets.Search && Widgets.Search->IsFocused();
}
bool UCharacterSheetScreen::RouteTextKey(const GuiKeyEvent &e)
{
  return IsSearchFocused() ? Widgets.Search->OnKey(e) : false;
}
bool UCharacterSheetScreen::RouteTextChar(const GuiCharEvent &e)
{
  return IsSearchFocused() ? Widgets.Search->OnChar(e) : false;
}
void UCharacterSheetScreen::BuildEquipmentPanel(PageWidgets &page, UGuiPanel &body,
                                                const GuiTheme &theme)
{
  // Paper-doll panel (preview + equipment).
  {
    auto doll = std::make_unique<UGuiPanel>(&theme);
    doll->ReserveChildren(2 + page.ArmorSlots.size() + page.ToolSlots.size());
    page.DollPanel = doll.get();
    page.DollPanel->SetDrawBackground(true);

    auto eqHead = std::make_unique<UGuiLabel>(&theme, Tr("Equipment"));
    page.EquipmentHeader = eqHead.get();
    page.DollPanel->AddChild(std::move(eqHead));

    auto preview = std::make_unique<UGuiPreviewViewport>(&theme);
    page.PreviewViewport = preview.get();
    page.PreviewViewport->SetOnRotationChanged([this](float, float)
    {
      if (Stats)
        try { RenderCharacterPreview(Stats->GetCharacterLookSnapshot()); }
        catch (const std::bad_alloc &) { /* Retry on the next refresh. */ }
    });
    page.DollPanel->AddChild(std::move(preview));

    const char *armorNames[4] = {"Head", "Chest", "Legs", "Feet"};
    for (int i = 0; i < 4; ++i)
    {
      auto slot = std::make_unique<UGuiSlot>(&theme);
      slot->SetLabel(Utf8::FirstCodepoint(Tr(armorNames[i])));
      slot->SetIconTexture(0);
      const size_t armorIndex = static_cast<size_t>(i);
      SlotAddress address;
      address.surface = SlotSurface::CharacterArmor;
      address.slot = armorIndex;
      slot->SetOnBeginDrag(
          [this, address, armorIndex]()
          {
            if (!Stats)
            {
              return;
            }
            const InventoryEntryRef entry = Stats->GetArmorEntryRef(armorIndex);
            if (!entry.empty)
            {
              Stats->BeginDragFromSlot(address, entry);
            }
          });
      slot->SetOnClick(
          [this, address, armorIndex]()
          {
            if (!Stats)
            {
              return;
            }
            const InventoryEntryRef entry = Stats->GetArmorEntryRef(armorIndex);
            if (entry.empty)
            {
              return;
            }
            Stats->BeginDragFromSlot(address, entry);
          });
      slot->SetOnActivate(
          [this, address, armorIndex](const GuiMouseEvent &event)
          {
            if (!Stats)
              return;
            const auto entry = Stats->GetArmorEntryRef(armorIndex);
            if (entry.empty)
              return;
            Stats->BeginDragFromSlot(address, entry);
            if (event.Mods & GuiKey::ModShift)
            {
              SlotAddress bag;
              bag.surface = SlotSurface::BackpackReturn;
              Stats->DropOnSlot(bag);
            }
            RefreshLabels();
          });
      page.ArmorSlots[i] = slot.get();
      page.DollPanel->AddChild(std::move(slot));
    }
    for (int i = 0; i < 2; ++i)
    {
      auto slot = std::make_unique<UGuiSlot>(&theme);
      slot->SetLabel(i == 0 ? Tr("RH") : Tr("LH"));
      slot->SetIconTexture(0);
      if (i == 0)
      {
        slot->SetOnBeginDrag(
            [this]()
            {
              if (!Stats)
              {
                return;
              }
              SlotAddress address;
              address.surface = SlotSurface::Hotbar;
              address.bar = Stats->GetActiveHotbarRow();
              address.slot = Stats->GetSelectedSlot(address.bar);
              const InventoryEntryRef entry =
                  Stats->GetHotbarEntryRef(address.bar, address.slot);
              if (!entry.empty)
              {
                Stats->BeginDragFromSlot(address, entry);
              }
            });
        slot->SetOnClick(
            [this]()
            {
              if (!Stats)
              {
                return;
              }
              SlotAddress address;
              address.surface = SlotSurface::Hotbar;
              address.bar = Stats->GetActiveHotbarRow();
              address.slot = Stats->GetSelectedSlot(address.bar);
              const InventoryEntryRef entry =
                  Stats->GetHotbarEntryRef(address.bar, address.slot);
              if (!entry.empty)
              {
                Stats->InventoryClick(address.bar * 10 + address.slot, false,
                                      false, false);
                return;
              }
              Stats->ApplyPendingAssignment(address.bar, address.slot);
            });
        slot->SetOnActivate(
            [this](const GuiMouseEvent &event)
            {
              if (!Stats)
                return;
              const auto row = Stats->GetActiveHotbarRow();
              const auto index = row * 10 + Stats->GetSelectedSlot(row);
              Stats->InventoryClick(index,
                                    event.Button == GuiMouseButton::Right,
                                    (event.Mods & GuiKey::ModShift) != 0,
                                    event.ClickCount == 2 &&
                                        event.Button == GuiMouseButton::Left);
              RefreshLabels();
            });
      }
      else
      {
        SlotAddress address;
        address.surface = SlotSurface::CharacterOffhand;
        slot->SetOnBeginDrag(
            [this, address]()
            {
              if (!Stats)
              {
                return;
              }
              const InventoryEntryRef entry = Stats->GetOffhandEntryRef();
              if (!entry.empty)
              {
                Stats->BeginDragFromSlot(address, entry);
              }
            });
        slot->SetOnClick(
            [this, address]()
            {
              if (!Stats)
              {
                return;
              }
              const InventoryEntryRef entry = Stats->GetOffhandEntryRef();
              if (entry.empty)
              {
                return;
              }
              Stats->BeginDragFromSlot(address, entry);
            });
      }
      if (i == 1)
        slot->SetOnActivate(
            [this](const GuiMouseEvent &event)
            {
              if (!Stats)
                return;
              const auto entry = Stats->GetOffhandEntryRef();
              if (entry.empty)
                return;
              SlotAddress source;
              source.surface = SlotSurface::CharacterOffhand;
              Stats->BeginDragFromSlot(source, entry);
              if (event.Mods & GuiKey::ModShift)
              {
                SlotAddress bag;
                bag.surface = SlotSurface::BackpackReturn;
                Stats->DropOnSlot(bag);
              }
              RefreshLabels();
            });
      page.ToolSlots[i] = slot.get();
      page.DollPanel->AddChild(std::move(slot));
    }

    body.AddChild(std::move(doll));
  }
}

void UCharacterSheetScreen::Build(UGuiContext &ctx)
{
  const GuiTheme &theme = ctx.GetTheme();
  const int rendererW = ctx.GetRenderer().GetWindowWidth();
  const int rendererH = ctx.GetRenderer().GetWindowHeight();
  const int width = Root || rendererW <= 0 ? ViewportW : rendererW;
  const int height = Root || rendererH <= 0 ? ViewportH : rendererH;
  PageWidgets page;

  auto root = std::make_unique<UGuiPanel>(&theme);
  root->SetDrawBackground(false);
  root->SetVisible(Visible);
  root->ReserveChildren(2);

  auto window = std::make_unique<UGuiWindow>(&theme, Tr("Player"));
  window->ReserveChildren(1);
  page.Window = window.get();

  auto body = std::make_unique<UGuiPanel>(&theme);
  page.BodyPanel = body.get();
  body->SetDrawBackground(false);
  body->ReserveChildren(14);

  auto meta = std::make_unique<UGuiLabel>(&theme, "");
  page.TitleMeta = meta.get();
  body->AddChild(std::move(meta));

  auto mode = std::make_unique<UGuiLabel>(&theme, "");
  page.ModeLabel = mode.get();
  page.ModeLabel->SetUseSecondaryColor(true);
  body->AddChild(std::move(mode));

  auto tabs = std::make_unique<UGuiTabBar>(&theme);
  page.Sections = tabs.get();
  page.Sections->SetTabs({Tr("Backpack"), Tr("Equipment"), Tr("Status"),
                          Tr("Appearance"), Tr("Catalog")});
  page.Sections->SetActiveTab(Section);
  page.Sections->SetOnTabChanged(
      [this](int section)
      {
        if (section == 4)
        {
          if (Stats)
            Stats->OpenPlayerWindow(4);
        }
        else
          SetSection(section);
      });
  body->AddChild(std::move(tabs));
  auto search = std::make_unique<UGuiTextInput>(&theme);
  page.Search = search.get();
  page.Search->SetClipboard(ctx.GetClipboard());
  page.Search->SetPlaceholder(Tr("Search..."));
  page.Search->SetOnEdited([this] { RefreshLabels(); });
  body->AddChild(std::move(search));
  auto sort = std::make_unique<UGuiButton>(&theme, Tr("Sort"));
  page.SortButton = sort.get();
  page.SortButton->SetOnClick(
      [this]
      {
        if (RecoveryMode)
        {
          const auto size = Stats->GetCharacterRecoveryCount();
          RecoveryOffset = RecoveryOffset + 40 < size ? RecoveryOffset + 40 : 0;
        }
        else if (Stats)
          Stats->SortInventory();
        RefreshLabels();
      });
  body->AddChild(std::move(sort));
  auto drop = std::make_unique<UGuiButton>(&theme, Tr("Drop"));
  page.DropButton = drop.get();
  page.DropButton->SetOnClick(
      [this]
      {
        if (Stats)
          Stats->DiscardInventory();
        RefreshLabels();
      });
  body->AddChild(std::move(drop));
  auto remove = std::make_unique<UGuiButton>(&theme, Tr("Clear template"));
  page.DeleteButton = remove.get();
  remove->SetOnClick(
      [this]
      {
        if (Stats)
          Stats->DeleteCreativeAssignment();
        RefreshLabels();
      });
  body->AddChild(std::move(remove));
  auto recovery = std::make_unique<UGuiButton>(&theme, Tr("Recover"));
  page.RecoveryButton = recovery.get();
  page.RecoveryButton->SetOnClick(
      [this]
      {
        RecoveryMode = !RecoveryMode;
        RecoveryOffset = 0;
        if (Stats)
          Stats->CancelDrag();
        RefreshLabels();
      });
  body->AddChild(std::move(recovery));
  auto hint = std::make_unique<UGuiLabel>(
      &theme,
      Tr("Click: move | Right: split/place 1 | Shift: quick | Ctrl: pin"));
  page.InventoryHint = hint.get();
  body->AddChild(std::move(hint));
  auto toggle = std::make_unique<UGuiButton>(&theme, Tr("Appearance"));
  page.AppearanceToggle = toggle.get();
  toggle->SetOnClick([this] { SetSection(EditingAppearance ? 1 : 3); });
  body->AddChild(std::move(toggle));
  auto customization = std::make_unique<UGuiPanel>(&theme);
  customization->ReserveChildren(1 + page.AppearanceButtons.size() + 3);
  page.AppearancePanel = customization.get();

  auto appTabs = std::make_unique<UGuiTabBar>(&theme);
  page.AppearanceTabs = appTabs.get();
  page.AppearanceTabs->SetTabs(
      {Tr("Body"), Tr("Face"), Tr("Clothes"), Tr("Gear")});
  page.AppearanceTabs->SetActiveTab(AppearanceCategory);
  page.AppearanceTabs->SetOnTabChanged(
      [this](int cat)
      {
        AppearanceCategory = std::clamp(cat, 0, 3);
        RefreshLabels();
      });
  customization->AddChild(std::move(appTabs));

  for (int row = 0; row < 6; ++row)
  {
    auto button = std::make_unique<UGuiButton>(&theme, "");
    page.AppearanceButtons[row] = button.get();
    button->SetOnClick([this, row] { HandleAppearanceRowClick(row); });
    customization->AddChild(std::move(button));
  }

  auto randBtn = std::make_unique<UGuiButton>(&theme, Tr("Randomize"));
  page.AppearanceRandomize = randBtn.get();
  randBtn->SetOnClick(
      [this]
      {
        DraftAppearance = RollRandomHumanAppearance(++AppearanceRandomCounter *
                                                        0x9e3779b97f4a7c15ULL ^
                                                    DraftOwnerId);
        DraftSkin.clear();
        RefreshLabels();
      });
  customization->AddChild(std::move(randBtn));

  auto applyBtn = std::make_unique<UGuiButton>(&theme, Tr("Apply"));
  page.AppearanceApply = applyBtn.get();
  applyBtn->SetOnClick(
      [this]
      {
        if (Stats && !Stats->ApplyHumanAppearance(DraftAppearance, DraftSkin))
          return;
        DraftInitialized = false;
        SetSection(1);
      });
  customization->AddChild(std::move(applyBtn));

  auto cancelBtn = std::make_unique<UGuiButton>(&theme, Tr("Cancel"));
  page.AppearanceCancel = cancelBtn.get();
  cancelBtn->SetOnClick(
      [this]
      {
        DraftInitialized = false;
        SetSection(1);
      });
  customization->AddChild(std::move(cancelBtn));

  body->AddChild(std::move(customization));

  BuildEquipmentPanel(page, *body, theme);

  {
    auto bag = std::make_unique<UGuiPanel>(&theme);
    bag->ReserveChildren(page.BagSlots.size());
    page.BagPanel = bag.get();
    page.BagPanel->SetDrawBackground(true);
    for (size_t i = 0; i < 40; ++i)
    {
      auto slot = std::make_unique<UGuiSlot>(&theme);
      slot->SetOnBeginDrag(
          [this, i]
          {
            if (RecoveryMode)
              return;
            if (Stats)
              Stats->InventoryClick(i, false, false, false);
          });
      slot->SetOnActivate(
          [this, i](const GuiMouseEvent &event)
          {
            if (!Stats)
              return;
            if (RecoveryMode)
            {
              Stats->RecoverInventory(RecoveryOffset + i);
              RefreshLabels();
              return;
            }
            if (event.Mods & GuiKey::ModControl)
            {
              Stats->ToggleInventorySlotPinned(i);
            }
            else
              Stats->InventoryClick(i, event.Button == GuiMouseButton::Right,
                                    (event.Mods & GuiKey::ModShift) != 0,
                                    event.ClickCount == 2 &&
                                        event.Button == GuiMouseButton::Left);
            RefreshLabels();
          });
      page.BagSlots[i] = slot.get();
      page.BagPanel->AddChild(std::move(slot));
    }
    body->AddChild(std::move(bag));
  }

  // Stats panel (vitals + attributes).
  {
    auto scroll = std::make_unique<UGuiScrollView>(&theme);
    page.StatsScroll = scroll.get();
    auto *stats = &scroll->Content();
    page.StatsPanel = stats;
    page.StatsPanel->SetDrawBackground(true);
    page.StatsPanel->ReserveChildren(FixedStatusRows);

    auto vitHead = std::make_unique<UGuiLabel>(&theme, Tr("Vitals"));
    page.VitalsHeader = vitHead.get();
    page.StatsPanel->AddChild(std::move(vitHead));

    for (int i = 0; i < 7; ++i)
    {
      auto lab = std::make_unique<UGuiLabel>(&theme, "");
      page.VitalLabels[i] = lab.get();
      page.StatsPanel->AddChild(std::move(lab));
    }

    auto attrHead = std::make_unique<UGuiLabel>(&theme, Tr("Attributes"));
    page.AttrsHeader = attrHead.get();
    page.StatsPanel->AddChild(std::move(attrHead));

    for (int i = 0; i < 7; ++i)
    {
      auto lab = std::make_unique<UGuiLabel>(&theme, "");
      page.AttrLabels[i] = lab.get();
      page.StatsPanel->AddChild(std::move(lab));
    }

    body->AddChild(std::move(scroll));
  }

  window->AddChild(std::move(body));
  root->AddChild(std::move(window));
  auto tooltip = std::make_unique<UGuiLabel>(&theme, "");
  page.Tooltip = tooltip.get();
  tooltip->SetVisible(false);
  tooltip->SetZOrder(1000);
  root->AddChild(std::move(tooltip));
  if (Root)
  {
    page.Search->SetText(Widgets.Search->GetText());
    page.TitleMeta->SetText(Widgets.TitleMeta->GetText());
    page.ModeLabel->SetText(Widgets.ModeLabel->GetText());
    for (size_t i = 0; i < page.VitalLabels.size(); ++i)
      page.VitalLabels[i]->SetText(Widgets.VitalLabels[i]->GetText());
    for (size_t i = 0; i < page.AttrLabels.size(); ++i)
      page.AttrLabels[i]->SetText(Widgets.AttrLabels[i]->GetText());
    page.PreviewViewport->SetAngles(Widgets.PreviewViewport->GetYaw(),
                                    Widgets.PreviewViewport->GetPitch());
    const auto &rows = Widgets.StatsPanel->GetChildren();
    page.StatsPanel->ReserveChildren(rows.size());
    for (size_t i = FixedStatusRows; i < rows.size(); ++i)
      page.StatsPanel->AddChild(std::make_unique<UGuiLabel>(
          &theme, static_cast<const UGuiLabel &>(*rows[i]).GetText()));
  }
  page.Sections->SetTabEnabled(4, Stats && Stats->GetWorldGameMode() == WorldGameMode::Creative);
  page.PreviewViewport->SetPreviewTexture(PreviewTexture);
  Relayout(page, *root, width, height);
  if (Root)
    page.StatsScroll->SetScrollY(Widgets.StatsScroll->GetScrollY());

  Widgets = page;
  Root = std::move(root);
  ViewportW = width;
  ViewportH = height;
}

void UCharacterSheetScreen::HandleAppearanceRowClick(int row)
{
  auto cycle = [](const auto &options, std::string &value)
  {
    size_t i = 0;
    while (i < options.size() && value != options[i])
      ++i;
    value = options[(i + 1) % options.size()];
  };

  if (AppearanceCategory == 0)
  {
    if (row == 0)
    {
      cycle(HumanAppearance::Bodies, DraftAppearance.bodyVariant);
      DraftAppearance.Normalize();
    }
    else if (row == 1)
    {
      const std::array<const char *, 3> outfits{"", "human_adventurer",
                                                "human_guard"};
      cycle(outfits, DraftSkin);
    }
    else if (row == 2)
      cycle(HumanAppearance::Hairstyles, DraftAppearance.hairstyleId);
    else if (row == 3)
      cycle(HumanAppearance::Colors, DraftAppearance.hairColorId);
    else if (row == 4)
    {
      static constexpr std::array<float, 5> kHeights{0.95f, 0.98f, 1.00f, 1.02f,
                                                     1.04f};
      size_t idx = 0;
      float bestDiff = 99.f;
      for (size_t i = 0; i < kHeights.size(); ++i)
      {
        const float d = std::abs(DraftAppearance.heightScale - kHeights[i]);
        if (d < bestDiff)
        {
          bestDiff = d;
          idx = i;
        }
      }
      DraftAppearance.heightScale = kHeights[(idx + 1) % kHeights.size()];
    }
    else if (row == 5)
    {
      if (!DiskRolePresetsLoaded)
      {
        DiskRolePresetsLoaded = true;
        if (auto *paths = IUPlatformPaths::TryGet())
          DiskRolePresets.LoadFromDirectory(paths->AssetRoot() /
                                            "models/skins/role_presets");
      }
      const auto &ids = AllRoleAppearancePresetIds();
      AppearancePresetIndex = (AppearancePresetIndex + 1) % ids.size();
      const std::string &roleId = ids[AppearancePresetIndex];
      const RoleAppearancePreset *diskPreset = DiskRolePresets.Find(roleId);
      const RoleAppearancePreset fallback =
          MakeBuiltinRoleAppearancePreset(roleId);
      const RoleAppearancePreset &preset = diskPreset ? *diskPreset : fallback;
      DraftAppearance = RollAppearanceFromPreset(
          preset, ++AppearanceRandomCounter * 0x517cc1b727220a95ULL);
      DraftSkin = preset.BaseSkinId;
    }
  }
  else if (AppearanceCategory == 1)
  {
    if (row == 0)
      cycle(HumanAppearance::SkinTones, DraftAppearance.skinToneId);
    else if (row == 1)
      cycle(HumanAppearance::EyeColors, DraftAppearance.eyeColorId);
    else if (row == 2)
      cycle(HumanAppearance::FaceStyles, DraftAppearance.faceStyleId);
    else if (row == 3)
    {
      if (DraftAppearance.bodyVariant != "female")
        cycle(HumanAppearance::FacialHairs, DraftAppearance.facialHairId);
    }
    else if (row == 4)
      cycle(HumanAppearance::Colors, DraftAppearance.hairColorId);
    else if (row == 5)
    {
      DraftAppearance = HumanAppearance{};
      DraftSkin.clear();
    }
  }
  else if (AppearanceCategory == 2)
  {
    if (row == 0)
      cycle(HumanAppearance::Tops, DraftAppearance.topId);
    else if (row == 1)
      cycle(HumanAppearance::ClothingColors, DraftAppearance.topPrimaryColor);
    else if (row == 2)
      cycle(HumanAppearance::ClothingColors, DraftAppearance.topAccentColor);
    else if (row == 3)
      cycle(HumanAppearance::Bottoms, DraftAppearance.bottomId);
    else if (row == 4)
      cycle(HumanAppearance::ClothingColors, DraftAppearance.bottomColor);
    else if (row == 5)
    {
      DraftAppearance.topId = "default";
      DraftAppearance.topPrimaryColor = "default";
      DraftAppearance.topAccentColor = "default";
      DraftAppearance.bottomId = "default";
      DraftAppearance.bottomColor = "default";
      DraftAppearance.footwearId = "default";
      DraftAppearance.footwearColor = "default";
      DraftAppearance.outerwearId = "none";
      DraftAppearance.outerwearColor = "default";
    }
  }
  else if (AppearanceCategory == 3)
  {
    if (row == 0)
      cycle(HumanAppearance::Footwears, DraftAppearance.footwearId);
    else if (row == 1)
      cycle(HumanAppearance::ClothingColors, DraftAppearance.footwearColor);
    else if (row == 2)
      cycle(HumanAppearance::Outerwears, DraftAppearance.outerwearId);
    else if (row == 3)
      cycle(HumanAppearance::ClothingColors, DraftAppearance.outerwearColor);
    else if (row == 4)
      cycle(HumanAppearance::HeadwearAccessories,
            DraftAppearance.headwearAccessoryId);
    else if (row == 5)
      cycle(HumanAppearance::BackAccessories, DraftAppearance.backAccessoryId);
  }
  RefreshLabels();
}

void UCharacterSheetScreen::SetSection(int section)
{
  Section = std::clamp(section, 0, 3);
  EditingAppearance = Section == 3;
  if (Widgets.Sections && Widgets.Sections->GetActiveTab() != Section)
    Widgets.Sections->SetActiveTab(Section);
  if (Widgets.Search)
    Widgets.Search->SetFocused(false);
  if (Stats)
    Stats->CancelDrag();
  Relayout();
  RefreshLabels();
}
bool UCharacterSheetScreen::IsEditingText() const
{
  return Widgets.Search && Widgets.Search->IsFocused();
}

void UCharacterSheetScreen::Update(double /*dt*/)
{
  if (Visible)
  {
    try
    {
      if (Icons && Icons->PendingItemIcons())
        Icons->WarmupItemIcons(3);
    }
    catch (const std::bad_alloc &) { /* The icon queue retains the current request. */ }
    RefreshLabels();
  }
}

void UCharacterSheetScreen::OnViewportChanged(int width, int height)
{
  UGuiScreenBase::OnViewportChanged(width, height);
  Relayout();
}

std::string UCharacterSheetScreen::GetSectionStateKey() const
{
  return (Widgets.Search ? Widgets.Search->GetText() : "") + "|" +
         std::to_string(RecoveryMode) + "|" + std::to_string(RecoveryOffset) +
         "|" + std::to_string(Widgets.StatsScroll->GetScrollY()) + "|" +
         std::to_string(AppearanceCategory) + "|" +
         DraftAppearance.Key() + "|" + DraftSkin + "|" +
         std::to_string(Widgets.PreviewViewport->GetYaw()) + "|" +
         std::to_string(Widgets.PreviewViewport->GetPitch());
}
GuiRect UCharacterSheetScreen::GetSearchBounds() const
{
  return Widgets.Search->GetBounds();
}
GuiRect UCharacterSheetScreen::GetRecoveryButtonBounds() const
{
  return Widgets.RecoveryButton->GetBounds();
}
GuiRect UCharacterSheetScreen::GetBackpackSlotBounds(size_t index) const
{
  return Root && index < Widgets.BagSlots.size() ? Widgets.BagSlots[index]->GetBounds() : GuiRect{};
}
GLuint UCharacterSheetScreen::GetBackpackIconTexture(size_t index) const
{
  return Root && index < Widgets.BagSlots.size() ? Widgets.BagSlots[index]->GetIconTexture() : 0;
}
} // namespace cutum
