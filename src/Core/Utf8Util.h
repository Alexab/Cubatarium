#ifndef CUTUM_UTF8_UTIL_H
#define CUTUM_UTF8_UTIL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace cutum::Utf8
{

inline bool IsContinuation(unsigned char b) noexcept
{
  return (b & 0xc0u) == 0x80u;
}

inline bool IsPrintableCodepoint(char32_t cp) noexcept
{
  if (cp < 0x20u || cp == 0x7fu)
    return false;
  if (cp >= 0x80u && cp <= 0x9fu)
    return false;
  if (cp >= 0xd800u && cp <= 0xdfffu)
    return false;
  if (cp > 0x10ffffu)
    return false;
  return true;
}

/// Decodes one UTF-8 sequence from the front of @p text and advances @p text.
/// Returns true on a valid Unicode scalar value; on invalid/truncated bytes
/// consumes the invalid lead/prefix, sets @p outCp to U'?', and returns false.
inline bool DecodeNext(std::string_view &text, char32_t &outCp) noexcept
{
  if (text.empty())
  {
    outCp = 0;
    return false;
  }
  const unsigned char b0 = static_cast<unsigned char>(text[0]);
  if (b0 < 0x80u)
  {
    text.remove_prefix(1);
    outCp = static_cast<char32_t>(b0);
    return true;
  }
  size_t len = 0;
  char32_t cp = 0;
  char32_t minCp = 0;
  if (b0 >= 0xc2u && b0 <= 0xdfu)
  {
    len = 2;
    cp = b0 & 0x1fu;
    minCp = 0x80u;
  }
  else if (b0 >= 0xe0u && b0 <= 0xefu)
  {
    len = 3;
    cp = b0 & 0x0fu;
    minCp = 0x800u;
  }
  else if (b0 >= 0xf0u && b0 <= 0xf4u)
  {
    len = 4;
    cp = b0 & 0x07u;
    minCp = 0x10000u;
  }
  else
  {
    text.remove_prefix(1);
    outCp = U'?';
    return false;
  }

  size_t consumed = 1;
  bool valid = (text.size() >= len);
  for (size_t i = 1; i < len && i < text.size(); ++i)
  {
    const unsigned char bx = static_cast<unsigned char>(text[i]);
    if (!IsContinuation(bx))
    {
      valid = false;
      break;
    }
    cp = (cp << 6) | static_cast<char32_t>(bx & 0x3fu);
    ++consumed;
  }
  text.remove_prefix(consumed);
  if (!valid || consumed != len || cp < minCp || cp > 0x10ffffu ||
      (cp >= 0xd800u && cp <= 0xdfffu))
  {
    outCp = U'?';
    return false;
  }
  outCp = cp;
  return true;
}

inline void EncodeAppend(char32_t cp, std::string &out)
{
  if (cp < 0x80u)
  {
    out.push_back(static_cast<char>(cp));
  }
  else if (cp < 0x800u)
  {
    out.push_back(static_cast<char>(0xc0u | (cp >> 6)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  else if (cp < 0x10000u)
  {
    if (cp >= 0xd800u && cp <= 0xdfffu)
      return;
    out.push_back(static_cast<char>(0xe0u | (cp >> 12)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
  else if (cp <= 0x10ffffu)
  {
    out.push_back(static_cast<char>(0xf0u | (cp >> 18)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
}

inline void PopLastCodepoint(std::string &s) noexcept
{
  if (s.empty())
    return;
  while (!s.empty() && IsContinuation(static_cast<unsigned char>(s.back())))
  {
    s.pop_back();
  }
  if (!s.empty())
  {
    s.pop_back();
  }
}

inline size_t CountCodepoints(std::string_view text) noexcept
{
  size_t count = 0;
  std::string_view rest = text;
  char32_t cp = 0;
  while (!rest.empty())
  {
    DecodeNext(rest, cp);
    ++count;
  }
  return count;
}

inline std::string_view TruncateBytes(std::string_view text,
                                      size_t maxBytes) noexcept
{
  if (text.size() <= maxBytes)
    return text;
  size_t end = maxBytes;
  while (end > 0 && IsContinuation(static_cast<unsigned char>(text[end])))
  {
    --end;
  }
  return text.substr(0, end);
}

inline std::string FirstCodepoint(std::string_view text)
{
  if (text.empty())
    return {};
  std::string_view rest = text;
  char32_t cp = 0;
  DecodeNext(rest, cp);
  return std::string(text.substr(0, text.size() - rest.size()));
}

inline char32_t FoldLowerCodepoint(char32_t cp) noexcept
{
  if (cp >= U'A' && cp <= U'Z')
    return cp + (U'a' - U'A');
  // Cyrillic А..Я -> а..я
  if (cp >= 0x0410u && cp <= 0x042fu)
    return cp + 0x20u;
  // Cyrillic Ё -> ё
  if (cp == 0x0401u)
    return 0x0451u;
  // Extended Cyrillic Ѐ..Џ -> ѐ..џ
  if (cp >= 0x0400u && cp <= 0x040fu)
    return cp + 0x50u;
  // Latin-1 uppercase À..Ö, Ø..Þ
  if ((cp >= 0x00c0u && cp <= 0x00d6u) || (cp >= 0x00d8u && cp <= 0x00deu))
    return cp + 0x20u;
  return cp;
}

inline std::string ToLower(std::string_view text)
{
  std::string out;
  out.reserve(text.size());
  std::string_view rest = text;
  char32_t cp = 0;
  while (!rest.empty())
  {
    if (DecodeNext(rest, cp))
    {
      EncodeAppend(FoldLowerCodepoint(cp), out);
    }
    else
    {
      out.push_back('?');
    }
  }
  return out;
}

} // namespace cutum::Utf8

#endif // CUTUM_UTF8_UTIL_H
