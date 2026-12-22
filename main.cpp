/* @MediaPlayer by HassanIQ777 */

#include "ClipBoard.hpp"
#include "declarations.hpp"
#include "helpers.hpp"
#include "libutils/LoadingBar.hpp"
#include "libutils/funcs.hpp"
#include <sys/wait.h>

static void printFiles(const Browser &b, size_t rows) {
  using namespace color;

  const size_t width = funcs::getTerminalWidth();
  std::string border;
  for (size_t i = 0; i < width; i++)
    border += BORDER_CHAR;

  const size_t count = b.view.size();
  print(TXT_CYAN, A_BOLD);
  funcs::printLeftMiddleRight("Select media " +
                                  std::to_string(count ? b.selected + 1 : 0) +
                                  " / " + std::to_string(count) + ":",
                              "", quickTime());
  print(A_RESET, '\n', TXT_BLUE, border, A_RESET, '\n');

  if (count == 0)
    print("No files available. Press [r] to reset.\n");

  for (size_t i = b.top; i < std::min(b.top + rows, count); i++) {
    const std::string number = std::to_string(i + 1);
    const std::string name =
        trimStr(b.library[b.view[i]].path.filename().string(), number.length());
    if (i == b.selected)
      print(A_BOLD, TXT_YELLOW, number, A_RESET, ' ', A_BOLD,
            bg_rgb(80, 80, 80), fg_rgb(120, 255, 120), name, A_RESET, '\n');
    else
      print(TXT_YELLOW, number, A_RESET, ' ', name, '\n');
  }

  print(TXT_BLUE, border, A_RESET, '\n');
}

static void rescan(Browser &browser, const Paths &paths) {
  Loadingbar::Spinner spinner{
      {"⣾", "⣽", "⣻", "⢿", "⡿", "⣟", "⣯", "⣷"}, 100, "Fetching files"};
  browser.library = scanMedia(paths);
  browser.alpha = false;
  browser.showAll();
} // spinner stops itself here. Thanks, destructor

static void play(const Globals &g, const fs::path &file, bool is_mobile) {
  const std::string fp = file.string();
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) {
    waitKey("\nThat file is gone. Press [R] to refetch.\n");
    return;
  }

  addToLatestMedia(g.paths, fp);
  File::insertline(g.paths.history, fp + DELIM + funcs::currentTime(), 0);

  if (is_mobile && isVideoFile(file) && !g.settings.is_audio_only) {
    if (run({"am", "start", "-a", "android.intent.action.VIEW", "-d",
             toFileUri(fp), "-n", "is.xyz.mpv/.MPVActivity"}) != 0)
      waitKey("\nCouldn't open the mpv app.\n");
    return;
  }

  clearScreen();
  print("Launching:\n", file.parent_path().string(), "/\n");
  print("└── ", file.filename().string(), "\n\n");

  std::vector<std::string> command{"mpv"};
  if (g.settings.is_audio_only)
    command.push_back("--no-video");
  command.insert(command.end(), {"--", fp}); // "--": no more options

  if (run(command) == 127)
    waitKey("\nCouldn't launch mpv. Is it installed?\n");
  else if (is_mobile)
    termuxSendToast("Finished Playing " + file.filename().string());
}

static void printHelp(const Browser &b, bool is_mobile) {
  print("\nUp/Down to move, Left/Right to skip pages\n");
  print("[Enter/Space/Slash] Play\n");
  print("[s] Search\n");
  print(is_mobile ? "[S] Share media\n" : "[S] Copy file URI\n");
  print("[r] Reset\n");
  print("[R] Restart (refetches files)\n");
  print("[d] Delete selected media\n");
  print("[f] Change sorting mode. Current Mode: ",
        b.alpha ? "Alphabetical" : "Chronological", '\n');
  print("[,] Settings Menu\n");
  print("[.] Latest Media (most played)\n");
  print("[m] Start shuffle mode\n");
  print("[q] Quit\n");
  waitKey();
}

// returns false when the user wants out
static bool handleKey(const std::string &key, Globals &g, Browser &b,
                      bool is_mobile) {
  const size_t rows = g.settings.columns;
  const Media *media = b.current(); // may be nullptr!

  if (key == "\033[A") {
    b.move(-1);
  } else if (key == "\033[B") {
    b.move(+1);
  } else if (key == "\033[D") {
    b.page(-1, rows);
  } else if (key == "\033[C") {
    b.page(+1, rows);
  } else if (key == "q" || key == "Q") {
    return funcs::lowercase(prompt("\nConfirm exit [y/N]?: ")) != "y";
  } else if (key == "h" || key == "H") {
    printHelp(b, is_mobile);
  } else if (key == "r") {
    b.showAll();
  } else if (key == "R") {
    print('\n');
    rescan(b, g.paths);
  } else if (key == "f") {
    b.alpha = !b.alpha;
    b.sortView(); // sorts what you're looking at, search results included
    b.selected = b.top = 0;
  } else if (key == ",") {
    g.ui_state = UI_State::SETTINGS;
  } else if (key == ".") {
    std::vector<std::string> latest;
    for (const auto &[path, count] :
         byPlayCount(readPlayCounts(g.paths.latest_media)))
      latest.push_back(path);
    if (latest.empty())
      waitKey("\nNothing played yet.\n");
    else
      b.showOnly(latest);
  }
  // shuffle mode
  else if (key == "m") {
    g.ui_state = UI_State::SHUFFLE_MODE;
  }

  else if (key == "s") {
    print('\n', color::A_ITALIC, color::A_BOLD, color::TXT_YELLOW);
    const std::string needle = funcs::lowercase(prompt("Search: "));
    print(color::A_RESET);
    if (!needle.empty())
      b.search(needle, g.paths.home_dir);
  } else if (!media) {
    return true; // everything below needs a selected file
  } else if (key == "\n" || key == " " || key == "/") {
    play(g, media->path, is_mobile);
  } else if (key == "S" && is_mobile) {
    print("\nSharing ", media->path.string(), '\n');
    termuxShareFile(media->path.string());
  } else if (key == "S") {
    try {
      const std::string uri = toFileUri(media->path.string());
      copyToClipboard(uri);
      waitKey("\nCopied: " + uri);
    } catch (const std::exception &e) {
      waitKey(std::string("\nClipboard failed: ") + e.what());
    }
  } else if (key == "d") {
    const std::string answer =
        prompt("\nDelete '" + media->path.filename().string() + "'? [y/N]: ");
    if (funcs::lowercase(answer) != "y")
      return true; // deleting takes a clear yes
    std::error_code ec;
    if (fs::remove(media->path, ec))
      b.forgetCurrent(); // `media` dangles from here on
    else
      waitKey("\nFailed to delete this file.\n");
  }
  return true;
}

int main(int argc, char *argv[]) try {
  av_log_set_level(AV_LOG_ERROR); // hide ffmpeg warnings/info, keep real errors

  Globals globals;
  if (const auto code = parseArgs(CLIParser(argc, argv), globals.paths))
    return *code;

  if (!isatty(STDIN_FILENO)) { // otherwise EOF makes the main loop spin forever
    std::cerr << "Mediaplayer needs an interactive terminal.\n";
    return 1;
  }

  const bool is_mobile = std::getenv("ANDROID_DATA") != nullptr;
  Browser browser;
  bool found_media = false;

  { // everything in this block runs on the alternate screen
    const TerminalGuard terminal;
    std::signal(SIGINT, SIGINT_handle); // after the guard saved the settings

    assignPaths(globals.paths);
    createFiles(globals.paths);
    globals.settings.loadOrCreate(globals.paths.settings);
    rescan(browser, globals.paths);

    found_media = !browser.library.empty();
    bool running = found_media;
    while (running && !std::feof(stdin)) {
      clearScreen();
      if (globals.ui_state == UI_State::SETTINGS) {
        settingsMenu(globals);
        continue;
      }

      if (globals.ui_state == UI_State::SHUFFLE_MODE) {
        int ok = shuffleMenu(globals, browser);
        if (!ok) {
          print("Nothing to shuffle. Try increasing the max shuffle media "
                "duration in settings.\n");
          waitKey();
        }
        continue;
      }

      browser.follow(globals.settings.columns);
      printFiles(browser, globals.settings.columns);
      print(" [h] Help | [s] Search | [q] Quit");
      std::cout.flush();

      running = handleKey(funcs::getKeyPress(), globals, browser, is_mobile);
    }
  } // terminal restored; anything printed from here on is visible

  if (!found_media) {
    std::cerr << "No media found in " << globals.paths.home_dir << '\n';
    return 1;
  }

  print('\n');
  funcs::printCentered("Thanks for using Mediaplayer!\n");
  funcs::printCentered("By HassanIQ777\n");
} catch (const std::exception &e) { // function-try-block
  std::cerr << "\nMediaplayer crashed: " << e.what() << '\n';
  return 1;
}

/* TODO:
 1.

*/