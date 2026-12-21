#pragma once
#include "ThirdParty/miniaudio.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cutum
{
// Explicit flight QA only. Render the game's mixer on the audio thread to
// an offline PCM sink. No microphone or system mix, no physical device.
struct AudioCapture
{
  ma_encoder Encoder{};
  std::ofstream Trace;
  bool Requested = false;
  bool Ready = false;
  double Fraction = 0;
  std::uint64_t Frames = 0;
  float Peak = 0;
  bool Failed = false;
  AudioCapture()
  {
    const auto *dir = std::getenv("CUBATARIUM_AUDIO_QA");
    if (!dir || !*dir)
      return;
    Requested = true;
    auto path = std::filesystem::path(dir);
    Trace.open(path / "events.tsv");
    auto config =
        ma_encoder_config_init(ma_encoding_format_wav, ma_format_f32, 2, 44100);
    if (Trace)
      Ready = ma_encoder_init_file((path / "mix.wav").string().c_str(), &config,
                                   &Encoder) == MA_SUCCESS;
  }
  void Render(ma_engine *engine, float dt)
  {
    if (!Ready || !engine)
      return;
    Fraction += 44100. * std::min(dt, .5f);
    std::array<float, 2048> buf;
    while (Fraction >= 1.)
    {
      const auto n =
          std::min<ma_uint64>(1024, static_cast<ma_uint64>(Fraction));
      ma_uint64 written = 0;
      if (ma_engine_read_pcm_frames(engine, buf.data(), n, nullptr) !=
              MA_SUCCESS ||
          ma_encoder_write_pcm_frames(&Encoder, buf.data(), n, &written) !=
              MA_SUCCESS ||
          written != n)
      {
        Failed = true;
        break;
      }
      for (unsigned i = 0; i < 2 * n; ++i)
      {
        if (!std::isfinite(buf[i]))
          Failed = true;
        Peak = std::max(Peak, std::abs(buf[i]));
      }
      Frames += n;
      Fraction -= n;
    }
  }
  ~AudioCapture()
  {
    if (Ready)
      ma_encoder_uninit(&Encoder);
  }
};
} // namespace cutum
