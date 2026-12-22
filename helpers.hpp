// helpers.hpp

#pragma once

#include "declarations.hpp"
#include "libutils/CLIParser.hpp"
#include "libutils/File.hpp"
#include "libutils/Random.hpp"
#include "libutils/color.hpp"
#include "libutils/funcs.hpp"
#include "shuffle.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <map>
#include <numeric>
#include <optional>
#include <poll.h>
#include <set>
#include <string_view>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

// ──────────────────────────────  Terminal  ──────────────────────────────

inline termios g_cooked_terminal{}; // how the shell lent it to us

// RAII: no matter how we leave (return, exception), the terminal comes back
struct TerminalGuard {
  TerminalGuard() {
    tcgetattr(STDIN_FILENO, &g_cooked_terminal);
    funcs::alternativeTerminal();
  }
  ~TerminalGuard() {
    funcs::restoreTerminal();
    std::cout.flush();
  }
  TerminalGuard(const TerminalGuard &) = delete;
  TerminalGuard &operator=(const TerminalGuard &) = delete;
};

// Only async-signal-safe calls allowed in here: no cout, no sleep, no exit()
inline void SIGINT_handle(int) {
  tcsetattr(STDIN_FILENO, TCSANOW, &g_cooked_terminal);
  constexpr char bye[] = "\033[0m\033[?1049l\nInterrupted.\n";
  if (write(STDOUT_FILENO, bye, sizeof bye - 1) < 0) { /* nobody to tell */
  }
  _exit(130);
}

inline void clearScreen() { print("\033[2J\033[3J\033[H"); } // no system()

inline std::string prompt(const std::string &label) {
  print(label);
  std::cout.flush();
  std::string line;
  if (!std::getline(std::cin, line)) { // Ctrl+D: treat as "never mind"
    std::cin.clear();
    std::clearerr(stdin);
    return "";
  }
  return line;
}

inline void waitKey(const std::string &message = "") {
  print(message);
  std::cout.flush();
  funcs::getKeyPress();
}

// ──────────────────────────────  Processes  ─────────────────────────────

// No shell involved, so a file called `$(rm -rf ~).mp3` is just a weird name.
// Returns the exit code (127: couldn't start, 128+N: killed by signal N).
inline int run(std::vector<std::string> args) {
  std::vector<char *> argv;
  for (std::string &a : args)
    argv.push_back(a.data());
  argv.push_back(nullptr); // execvp's "the end"

  std::cout.flush(); // or the child inherits our unflushed text

  // Ctrl+C belongs to the child while it runs (same deal system() gives you)
  const auto previous = std::signal(SIGINT, SIG_IGN);
  const pid_t pid = fork();
  if (pid == 0) {
    std::signal(SIGINT, SIG_DFL);
    execvp(argv[0], argv.data());
    _exit(127); // only reached if exec failed
  }

  int status = 0;
  const bool waited = pid > 0 && waitpid(pid, &status, 0) == pid;
  std::signal(SIGINT, previous);
  if (!waited)
    return 127;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

inline void termuxSendToast(const std::string &message) {
  run({"termux-toast", "-s", "-g", "top", "-b", "#33ffff", "-c", "yellow",
       message});
}

inline void termuxShareFile(const std::string &filename) {
  run({"termux-share", "-a", "send", filename});
}

// ───────────────────────────────  Media  ────────────────────────────────

inline constexpr std::array<std::string_view, 8> VIDEO_EXTENSIONS{
    {".mp4", ".mkv", ".mov", ".avi", ".wmv", ".flv", ".webm", ".mpeg"}};
inline constexpr std::array<std::string_view, 8> AUDIO_EXTENSIONS{
    {".mp3", ".wav", ".flac", ".aac", ".ogg", ".m4a", ".wma", ".aiff"}};

// a template instead of `const auto &`: that spelling is C++20
template <size_t N>
inline bool hasExtension(const fs::path &file,
                         const std::array<std::string_view, N> &list) {
  const std::string ext = funcs::lowercase(file.extension().string());
  return std::find(list.begin(), list.end(), std::string_view(ext)) !=
         list.end();
}

inline bool isVideoFile(const fs::path &f) {
  return hasExtension(f, VIDEO_EXTENSIONS);
}
inline bool isAudioFile(const fs::path &f) {
  return hasExtension(f, AUDIO_EXTENSIONS);
}
inline bool isMediaFile(const fs::path &f) {
  return isVideoFile(f) || isAudioFile(f);
}

struct Media {
  fs::path path;
  fs::file_time_type mtime; // asked once, remembered forever
  std::string key;          // lowercase file name, for sorting
};

// absolute, no "..", no trailing slash: one spelling per path
inline std::string cleanPath(const fs::path &p) {
  std::string s = fs::absolute(p).lexically_normal().string();
  while (s.size() > 1 && s.back() == '/')
    s.pop_back();
  return s;
}

// A hand-rolled walk: an unreadable folder costs you that folder, not the app.
// Symlinked folders are not followed, so loops can't trap us.
inline std::vector<Media> scanMedia(const Paths &paths) {
  std::set<std::string> excluded;
  for (const std::string &line : File::readfile(paths.exception_list))
    excluded.insert(cleanPath(line));

  std::vector<Media> found;
  std::vector<fs::path> todo{paths.home_dir};

  while (!todo.empty()) {
    const fs::path dir = std::move(todo.back());
    todo.pop_back();

    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec)) {
      const fs::directory_entry &entry = *it;
      if (excluded.count(entry.path().string()))
        continue;

      std::error_code bad;
      if (entry.is_directory(bad)) {
        if (!entry.is_symlink(bad))
          todo.push_back(entry.path());
      } else if (isMediaFile(entry.path()) && entry.is_regular_file(bad)) {
        const auto mtime = entry.last_write_time(bad);
        if (!bad)
          found.push_back({entry.path(), mtime,
                           funcs::lowercase(entry.path().filename().string())});
      }
    }
  }
  return found;
}

// ──────────────────────────────  Browser  ───────────────────────────────

// `library` is the single source of truth. `view` only holds indices into it,
// so search / sort / latest can never get names and paths out of step.
struct Browser {
  std::vector<Media> library;
  std::vector<size_t> view;
  size_t selected = 0;
  size_t top = 0; // first visible row. The bottom is derived, never stored
  bool alpha = false;

  void sortView() { // stable, so equal keys keep a predictable order
    std::stable_sort(view.begin(), view.end(), [&](size_t a, size_t b) {
      const Media &x = library[a], &y = library[b];
      return alpha ? x.key < y.key : x.mtime > y.mtime; // else: newest first
    });
  }

  void showAll() {
    view.resize(library.size());
    std::iota(view.begin(), view.end(), size_t{0});
    sortView();
    selected = top = 0;
  }

  void search(const std::string &needle, const fs::path &root) {
    view.clear();
    for (size_t i = 0; i < library.size(); i++) {
      // relative to root, so searching "home" doesn't match everything
      const std::string name = library[i].path.lexically_relative(root);
      if (funcs::hasSequence(funcs::lowercase(name), needle))
        view.push_back(i);
    }
    sortView();
    selected = top = 0;
  }

  // shows exactly these paths, in this order
  void showOnly(const std::vector<std::string> &paths) {
    std::map<std::string, size_t> where;
    for (size_t i = 0; i < library.size(); i++)
      where[library[i].path.string()] = i;

    view.clear();
    for (const std::string &p : paths)
      if (const auto it = where.find(p); it != where.end())
        view.push_back(it->second);
    selected = top = 0;
  }

  // nullptr when there's nothing to act on: check once, crash never
  const Media *current() const {
    return selected < view.size() ? &library[view[selected]] : nullptr;
  }

  void forgetCurrent() {
    if (!current())
      return;
    const size_t gone = view[selected];
    library.erase(library.begin() + static_cast<std::ptrdiff_t>(gone));
    view.erase(view.begin() + static_cast<std::ptrdiff_t>(selected));
    for (size_t &i : view)
      i -= (i > gone); // the hole closes (bool moonlighting as 0 or 1)
  }

  void move(int direction) { // -1 up, +1 down, wraps around
    if (const size_t n = view.size())
      selected = (selected + (direction < 0 ? n - 1 : 1)) % n;
  }

  void page(int direction, size_t rows) {
    if (view.empty())
      return;
    if (direction < 0) {
      selected -= std::min(selected, rows);
      top -= std::min(top, rows);
    } else {
      selected = std::min(selected + rows, view.size() - 1);
      top += rows;
    }
  }

  // the ONLY place that keeps selected/top legal. Call before drawing.
  void follow(size_t rows) {
    const size_t n = view.size();
    selected = std::min(selected, n ? n - 1 : 0);
    top = std::min(top, selected);
    if (selected >= top + rows)
      top = selected - rows + 1;
    top = std::min(top, n > rows ? n - rows : 0);
  }
};

// ─────────────────────────────  Latest media  ───────────────────────────

// each line: <path> DELIM <times played>. Junk lines are skipped, not fatal.
inline std::map<std::string, size_t> readPlayCounts(const fs::path &file) {
  std::map<std::string, size_t> plays;
  for (const std::string &line : File::readfile(file)) {
    const size_t cut = line.rfind(DELIM);
    if (cut == std::string::npos)
      continue;
    size_t count = 0;
    const char *last = line.data() + line.size();
    const auto [end, ec] = std::from_chars(line.data() + cut + 1, last, count);
    if (ec == std::errc{} && end == last)
      plays[line.substr(0, cut)] = count;
  }
  return plays;
}

// most played first
inline std::vector<std::pair<std::string, size_t>>
byPlayCount(const std::map<std::string, size_t> &plays) {
  std::vector<std::pair<std::string, size_t>> items(plays.begin(), plays.end());
  std::stable_sort(
      items.begin(), items.end(),
      [](const auto &a, const auto &b) { return a.second > b.second; });
  return items;
}

inline void addToLatestMedia(const Paths &paths, const std::string &file) {
  auto plays = readPlayCounts(paths.latest_media);
  plays[file]++;

  std::vector<std::string> result;
  for (const auto &[path, count] : byPlayCount(plays)) {
    std::error_code ec;
    if (fs::is_regular_file(path, ec))
      result.push_back(path + DELIM + std::to_string(count));
  }
  File::writefile(paths.latest_media, result);
}

// ──────────────────────────────  UI pieces  ─────────────────────────────

inline std::string quickTime() {
  const std::time_t now = std::time(nullptr);
  std::ostringstream oss;
  oss << std::put_time(std::localtime(&now), "%I:%M %p");
  return oss.str();
}

inline void printLogo() {
  print(color::A_BOLD);
  funcs::printLeftMiddleRight(Globals::VERSION, "Mediaplayer Settings",
                              quickTime());
  print(color::A_RESET, '\n');
}

// Counts UTF-8 characters instead of bytes, and never cuts one in half.
// (double-width glyphs like CJK/emoji still count as one)
inline std::string trimStr(std::string text, size_t used) {
  // a file name must not be able to send escape codes to your terminal
  std::replace_if(
      text.begin(), text.end(),
      [](unsigned char c) { return c < 32 || c == 127; }, '?');

  const size_t width = funcs::getTerminalWidth();
  const size_t room = width > used + 1 ? width - used - 1 : 0;
  // continuation bytes look like 10xxxxxx; everything else starts a character
  const auto starts = [](unsigned char c) { return (c & 0xC0) != 0x80; };

  if (static_cast<size_t>(std::count_if(text.begin(), text.end(), starts)) <=
      room)
    return text;

  const size_t keep = room > 2 ? room - 2 : 0;
  size_t cut = 0;
  for (size_t seen = 0; cut < text.size(); cut++)
    if (starts(static_cast<unsigned char>(text[cut])) && ++seen > keep)
      break;
  return text.substr(0, cut) + "··";
}

inline void setColumns(Globals &g) {
  const std::string input = prompt("\n\nNew max column number:\n> ");

  size_t amount = 0;
  const char *last = input.data() + input.size();
  const auto [end, ec] = std::from_chars(input.data(), last, amount);

  // from_chars: no exceptions, no sneaky "-1", no accepting "12abc"
  if (ec != std::errc{} || end != last || amount < 1 ||
      amount > Settings::MAX_COLUMNS) {
    waitKey("Canceled: enter a number from 1 to 1000.");
    return;
  }

  g.settings.columns = amount;
  g.settings.save(g.paths.settings);
}

inline void setMaxDuration(Globals &g) {
  const std::string input = prompt("\n\nNew max duration (in minutes):\n> ");

  size_t amount = 0;
  const char *last = input.data() + input.size();
  const auto [end, ec] = std::from_chars(input.data(), last, amount);

  // from_chars: no exceptions, no sneaky "-1", no accepting "12abc"
  if (ec != std::errc{} || end != last || amount < 1) {
    waitKey("Canceled: enter a number from 1 to infinity.");
    return;
  }

  g.settings.max_duration = amount;
  g.settings.save(g.paths.settings);
}

inline void settingsMenu(Globals &g) {
  using namespace color;
  printLogo();

  print("\n", TXT_GREEN, A_BOLD, "Settings Menu", A_RESET, "\n\n");
  const auto item = [](const char *key, const auto &...text) {
    print(TXT_YELLOW, key, ") ", TXT_CYAN, text..., A_RESET, '\n');
  };
  item("1", "Columns: ", g.settings.columns);
  item("2", "Audio only: ", g.settings.is_audio_only ? "Yes" : "No");
  item("3", "Infinite shuffle: ", g.settings.loop_shuffle ? "Yes" : "No");
  item("4", "Max shuffle media duration: ", g.settings.max_duration, " min");
  item("9", "Clear latest media history");
  print('\n');
  item(",", "Go Back");

  print(TXT_BLUE, "\nSelect option:", A_RESET, " _");
  std::cout.flush();

  const std::string option = funcs::getKeyPress();
  if (option == "1") {
    setColumns(g);
  }

  else if (option == "2") {
    g.settings.is_audio_only = !g.settings.is_audio_only;
    g.settings.save(g.paths.settings);
  }

  else if (option == "3") {
    g.settings.loop_shuffle = !g.settings.loop_shuffle;
    g.settings.save(g.paths.settings);
  }

  if (option == "4") {
    setMaxDuration(g);
  }

  else if (option == "9") {
    File::writefile(g.paths.latest_media, {});
    waitKey("\nCleared latest media file.\n");
  }

  else if (option == ",") {
    g.ui_state = UI_State::MAIN_MENU;
  }
}

inline void shuffledPlay(const Globals &g, const fs::path &file) {
  const std::string fp = file.string();
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) {
    waitKey("\nThat file is gone. Press [R] to refetch.\n");
    return;
  }

  File::insertline(g.paths.history, fp + DELIM + funcs::currentTime(), 0);

  std::vector<std::string> command{"mpv"};
  if (g.settings.is_audio_only)
    command.push_back("--no-video");
  command.insert(command.end(), {"--", fp}); // "--": no more options

  if (run(command) == 127)
    waitKey("\nCouldn't launch mpv. Is it installed?\n");
}

// true if a key is hit within `wait`
inline bool keyPressedWithin(std::chrono::milliseconds wait) {
  termios old{};
  tcgetattr(STDIN_FILENO, &old);
  termios raw = old;
  raw.c_lflag &= ~(ICANON | ECHO);          // any key counts, no Enter, no echo
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw); // exorcise keys pressed earlier

  pollfd p{STDIN_FILENO, POLLIN, 0};
  bool hit = ::poll(&p, 1, static_cast<int>(wait.count())) > 0;

  tcsetattr(STDIN_FILENO, TCSAFLUSH, &old); // restore + swallow the key
  return hit;
}

inline int shuffleMenu(Globals &g, Browser &b) {
  using namespace color;
  using namespace std::chrono_literals;

  if (!g.settings.loop_shuffle) {
    g.ui_state = UI_State::MAIN_MENU;
  }

  std::vector<Media> shuffled, tmp = b.library;

  for (const auto &media : tmp) {
    const float duration =
        getMediaLength(media.path.string()); // how long the media is in seconds
    if (!isAudioFile(media.path) || duration < 60 ||
        duration > (g.settings.max_duration * 60)) {
      continue;
    }
    shuffled.push_back(media);
  }
  Random::shuffle(shuffled); // shuffles shuffled

  const int size = shuffled.size();
  int i = size;
  while (i-- > 0) {
    clearScreen();
    print(A_BOLD);
    funcs::printLeftMiddleRight(funcs::str(-i + size) + "/" + funcs::str(size),
                                "Shuffle Mode", quickTime());
    print(A_RESET, '\n');

    if (i == size - 1) {
      print("Started shuffling.\n\n"); // print only once
    }
    if (i < size - 1) {
      print("Previous: ", shuffled[i + 1].path.stem(), "\n");
    }

    print("Current : ", shuffled[i].path.stem(), "\n");

    if (i > 0) {
      print("Next    : ", shuffled[i - 1].path.stem(), "\n");
    }

    print("\n");
    shuffledPlay(g, shuffled[i].path);

    if (i == 0) { // no need to wait
      g.ui_state = UI_State::MAIN_MENU;
      break;
    }

    print("\nWaiting 5 seconds...\n");
    print("Note: Press anything now to quit shuffle mode.\n");

    if (keyPressedWithin(5s)) {
      g.ui_state = UI_State::MAIN_MENU;
      break;
    }
  }
  print("\nFinished shuffling.\n");
  return size;
}

// ───────────────────────────────  Startup  ──────────────────────────────

inline void assignPaths(Paths &p) {
  p.mediaplayer_dir = p.home_dir / "mediaplayer";
  p.exception_list = p.mediaplayer_dir / "exception-list";
  p.history = p.mediaplayer_dir / "history";
  p.latest_media = p.mediaplayer_dir / "latest-media";
  p.settings = p.mediaplayer_dir / "settings.json";
}

inline void createFiles(const Paths &p) {
  fs::create_directories(p.mediaplayer_dir); // throws with a readable message
  for (const fs::path *file : {&p.exception_list, &p.history, &p.latest_media})
    std::ofstream{*file, std::ios::app}; // creates if missing, never truncates
}

// nullopt = carry on; a number = exit with that code
inline std::optional<int> parseArgs(const CLIParser &parser, Paths &paths) {
  const int argc = parser.getArgc();

  if (argc == 2 && parser.hasFlag("-v")) {
    print("Mediaplayer version ", Globals::VERSION, '\n');
    return 0;
  }
  if (argc > 2 || parser.hasFlag("-h") || parser.hasFlag("--help")) {
    const std::string name = parser.getArg(0);
    print("Usage:\n");
    print(name, "           start program at $HOME\n");
    print(name, " <PATH>    specify custom home directory\n");
    print(name, " -v        to show version number\n");
    return 0;
  }

  const char *dir = argc == 2 ? parser.getArgv()[1] : std::getenv("HOME");
  std::error_code ec;
  if (!dir || !fs::is_directory(dir, ec)) {
    std::cerr << "'" << (dir ? dir : "$HOME") << "' is not a directory.\n";
    return 1;
  }
  paths.home_dir = cleanPath(dir); // "." stays valid from any other folder
  return std::nullopt;
}