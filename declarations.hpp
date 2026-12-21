// declarations.hpp

#pragma once

#include "json.hpp"
#include "libutils/funcs.hpp"
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using funcs::print;
using json = nlohmann::json;

inline const std::string BORDER_CHAR = "─";
inline constexpr char DELIM =
    '\x1F'; // ASCII "unit separator", finally employed

struct Paths { // files and dirs
  fs::path home_dir, mediaplayer_dir, exception_list, history, latest_media,
      settings;
};

enum class UI_State { MAIN_MENU, SETTINGS, SHUFFLE_MODE };

struct Settings {
  static constexpr long long MAX_COLUMNS = 1000;

  size_t columns = 15;
  bool is_audio_only = false;
  // whether shuffling infinitely loops
  bool loop_shuffle = false;
  // maximum allowed media duration in shuffle mode
  size_t max_duration = 600; // 10 minutes

  static Settings fromJson(const json &j) {
    Settings s; // starts from the defaults
    // read as SIGNED, so -1 in the file doesn't become 18 quintillion
    const long long wanted =
        j.value("columns", static_cast<long long>(s.columns));
    s.columns = static_cast<size_t>(std::clamp(wanted, 1LL, MAX_COLUMNS));
    s.is_audio_only = j.value("is_audio_only", s.is_audio_only);
    s.loop_shuffle = j.value("loop_shuffle", s.loop_shuffle);
    s.max_duration = j.value("max_duration", s.max_duration);
    return s;
  }

  json toJson() const {
    return json{{"columns", columns},
                {"is_audio_only", is_audio_only},
                {"loop_shuffle", loop_shuffle},
                {"max_duration", max_duration}};
  }

  void save(const fs::path &filepath) const {
    std::ofstream file(filepath);
    file << toJson().dump(4) << std::flush;
    if (!file)
      throw std::runtime_error("save(): couldn't write " + filepath.string());
  }

  // missing or broken file => write the defaults back
  void loadOrCreate(const fs::path &filepath) {
    if (std::ifstream file(filepath); file) {
      try {
        *this = fromJson(json::parse(file));
        return;
      } catch (const json::exception &) {
      }
    }
    *this = Settings{};
    save(filepath);
  }
};

struct Globals {
  static constexpr const char *VERSION = "26.12.21";

  Paths paths;
  UI_State ui_state = UI_State::MAIN_MENU;
  Settings settings;
};