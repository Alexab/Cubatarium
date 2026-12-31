#include "Console/ConsoleInputSanitize.h"
#include "Core/Utf8Util.h"

#include <algorithm>

namespace cutum
{

void ConsoleUtf8Sanitizer::FeedByte(std::string &line, unsigned char byte,
                                    size_t maxLen)
{
  if (line.size() >= maxLen)
  {
    Reset();
    return;
  }
  if (byte < 0x80u)
  {
    Reset();
    if (byte >= 32u && byte < 127u)
    {
      line.push_back(static_cast<char>(byte));
    }
    else if (byte == '\t' && !line.empty() && line.back() != ' ')
    {
      line.push_back(' ');
    }
    return;
  }

  if (Utf8::IsContinuation(byte))
  {
    if (ExpectedLen == 0 || PendingLen >= ExpectedLen)
    {
      Reset();
      return;
    }
    Pending[PendingLen++] = byte;
    if (PendingLen == ExpectedLen)
    {
      std::string_view seq(reinterpret_cast<const char *>(Pending), ExpectedLen);
      char32_t cp = 0;
      const bool ok = Utf8::DecodeNext(seq, cp) && seq.empty() &&
                      Utf8::IsPrintableCodepoint(cp);
      const size_t len = ExpectedLen;
      Reset();
      if (ok && line.size() + len <= maxLen)
      {
        line.append(reinterpret_cast<const char *>(Pending), len);
      }
    }
    return;
  }

  Reset();
  if (byte >= 0xc2u && byte <= 0xdfu)
  {
    Pending[0] = byte;
    PendingLen = 1;
    ExpectedLen = 2;
  }
  else if (byte >= 0xe0u && byte <= 0xefu)
  {
    Pending[0] = byte;
    PendingLen = 1;
    ExpectedLen = 3;
  }
  else if (byte >= 0xf0u && byte <= 0xf4u)
  {
    Pending[0] = byte;
    PendingLen = 1;
    ExpectedLen = 4;
  }
}

void AppendSanitizedConsoleByte(std::string &line, unsigned char byte)
{
  if (line.size() >= kConsoleMaxLineLength)
    return;
  if (byte >= 32 && byte < 127)
    line.push_back(static_cast<char>(byte));
  else if (byte == '\t' && !line.empty() && line.back() != ' ')
    line.push_back(' ');
}

std::string SanitizeConsoleLine(std::string_view input)
{
  std::string out;
  out.reserve(std::min(input.size(), kConsoleMaxLineLength));
  ConsoleUtf8Sanitizer sanitizer;
  for (unsigned char byte : input)
  {
    sanitizer.FeedByte(out, byte, kConsoleMaxLineLength);
    if (out.size() == kConsoleMaxLineLength)
      break;
  }
  return out;
}

std::string SanitizeConsolePaste(const std::string &raw, size_t currentLen,
                                 size_t maxTotalLen)
{
  if (currentLen >= maxTotalLen)
  {
    return {};
  }
  const size_t room = maxTotalLen - currentLen;
  std::string cleaned;
  cleaned.reserve(std::min(raw.size(), room));
  ConsoleUtf8Sanitizer sanitizer;
  for (unsigned char byte : raw)
  {
    sanitizer.FeedByte(cleaned, byte, room);
    if (cleaned.size() == room)
      break;
  }
  return cleaned;
}

} // namespace cutum
