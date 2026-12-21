// shuffle.hpp

#pragma once

#include <filesystem>
#include <memory>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/log.h>
}

namespace fs = std::filesystem;

// returns bitrate.
// unit is bits/sec (bps).
// returns -1 on failure.
inline int64_t getBitrate(const std::string &filepath) {
  // RAII: the context closes itself on every return path, no leaks.
  AVFormatContext *raw = nullptr;
  if (avformat_open_input(&raw, filepath.c_str(), nullptr, nullptr) != 0)
    return -1;

  std::unique_ptr<AVFormatContext, void (*)(AVFormatContext *)> fmt(
      raw, [](AVFormatContext *c) { avformat_close_input(&c); });

  if (avformat_find_stream_info(fmt.get(), nullptr) < 0)
    return -1;

  // Happy path: container knows its own bitrate.
  if (fmt->bit_rate > 0)
    return fmt->bit_rate;

  // Fallback: bits = file size * 8, seconds = duration / AV_TIME_BASE.
  const int64_t size = fmt->pb ? avio_size(fmt->pb) : -1;
  if (size > 0 && fmt->duration > 0 && fmt->duration != AV_NOPTS_VALUE)
    return size * 8 * AV_TIME_BASE / fmt->duration;

  return -1; // truly mysterious file; FFmpeg shrugs, so do we
}

// returns media duration in seconds.
// returns -1 on failure.
inline float getMediaLength(const std::string &filepath) {
  int file_size;
  try {
    file_size = fs::file_size(filepath);
  } catch (const std::filesystem::filesystem_error &e) {
    // std::cerr << "Error getting file size: " << e.what() << '\n';
    return -1;
  }

  int bitrate = getBitrate(filepath);
  if (bitrate == -1) {
    return -1;
  }
  return file_size / (static_cast<float>(bitrate) / 8);
}