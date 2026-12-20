// shuffle mode
// i want to know how to find the bitrate of a media file in C++

#pragma once

#include <filesystem>

extern "C" {
#include <libavformat/avformat.h>
}

namespace fs = std::filesystem;

// returns bitrate.
// unit is bits/sec (bps).
// returns -1 on failure.
inline int getBitrate(const std::string &filepath) {
  int bitrate = 0;
  AVFormatContext *fmt = nullptr;
  if (avformat_open_input(&fmt, filepath.c_str(), nullptr, nullptr) != 0) {
    return -1;
  }

  avformat_find_stream_info(fmt, nullptr);
  bitrate = fmt->bit_rate;

  return bitrate;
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