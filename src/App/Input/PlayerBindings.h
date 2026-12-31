#pragma once

#include "App/Settings/UiSettings.h"
#include <array>
#include <string_view>

namespace cutum::PlayerBindings
{

struct Binding
{
  const char *label;
  std::string UiSettings::*key;
};

inline constexpr std::array<Binding, 10> Bindings{{
    {"Console", &UiSettings::ConsoleKey},
    {"Chat", &UiSettings::ChatKey},
    {"Palette", &UiSettings::PaletteKey},
    {"World generation", &UiSettings::WorldGenKey},
    {"Inventory", &UiSettings::InventoryKey},
    {"Character", &UiSettings::CharacterKey},
    {"Recipe book", &UiSettings::CraftKey},
    {"Grab / place", &UiSettings::GrabKey},
    {"Windup / throw", &UiSettings::ThrowKey},
    {"Drop one", &UiSettings::DropKey},
}};

// GLFW printable key tokens are ASCII, with letters in upper case. Number
// keys select hotbar slots, so they are intentionally outside this set.
inline int KeyCode(std::string_view name)
{
  if (name == "grave")
    return 96;
  if (name.size() != 1)
    return -1;
  const char c = name.front();
  if (c >= 'a' && c <= 'z')
    return 'A' + c - 'a';
  if ((c >= 'A' && c <= 'Z') ||
      std::string_view("'-,./;=[\\]\x60").find(c) != std::string_view::npos)
    return c;
  return -1;
}

inline const char *Validate(const UiSettings &ui)
{
  std::array<bool, 128> used{};
  for (const auto &binding : Bindings)
  {
    const int code = KeyCode(ui.*binding.key);
    if (code < 0)
      return "Enter a letter, punctuation key or grave.";
    if (code == 'W' || code == 'A' || code == 'S' || code == 'D')
      return "W, A, S and D are reserved for movement.";
    if (used[code])
      return "Assign a different key to each action.";
    used[code] = true;
  }
  return nullptr;
}

} // namespace cutum::PlayerBindings
