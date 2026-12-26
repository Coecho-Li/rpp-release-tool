#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "client/api.hpp"
#include "client/config.hpp"
#include "client/http.hpp"
#include "client/messages.hpp"
#include "client/json_util.hpp"
#include "client/notify.hpp"
#include "client/render.hpp"
#include "i18n.hpp"

#ifndef RPP_VERSION
#define RPP_VERSION "unknown"
#endif

namespace rpp::client {
namespace {

enum ExitCode {
  kOk = 0,
  kBlocked = 1,
  kConfirm = 2,
  kConfig = 3,
  kUsage = 4,
  kApi = 5,
  kNetwork = 6,
};

struct Global {
  std::string server;
  std::string config_path;
  std::string lang;
  bool json = false;
  bool notify = true;
  bool no_notify = false;
  bool quiet = false;
  bool non_interactive = false;
  bool show_unchanged = false;
  bool show_unchanged_set = false;
  bool version = false;
  std::string error;
};

struct Parsed {
  std::vector<std::string> pos;
  std::map<std::string, std::vector<std::string>> opts;
  std::string error;

  bool has(const std::string& name) const { return opts.find(name) != opts.end(); }
  std::string get(const std::string& name, const std::string& fallback = {}) const {
    auto it = opts.find(name);
    if (it == opts.end() || it->second.empty()) return fallback;
    return it->second.back();
  }
  std::vector<std::string> all(const std::string& name) const {
    auto it = opts.find(name);
    return it == opts.end() ? std::vector<std::string>{} : it->second;
  }
};

struct TargetSpec {
  bool specified = false;
  std::string repo;
  std::string codename;
  std::string component;
};

struct PublishOptions {
  bool yes = false;
  bool ack = false;
  bool dry_run = false;
  bool has_typed = false;
  std::string typed;
};

std::string main_usage() { return ctr("c.help.main"); }
std::string upload_help() { return ctr("c.help.upload"); }
std::string uploads_help() { return ctr("c.help.uploads"); }
std::string upload_show_help() { return ctr("c.help.upload_show"); }
std::string upload_fix_help() { return ctr("c.help.upload_fix"); }
std::string preview_help() { return ctr("c.help.preview"); }
std::string publish_help() { return ctr("c.help.publish"); }
std::string job_help() { return ctr("c.help.job"); }
std::string sync_help() { return ctr("c.help.sync"); }
std::string repos_help() { return ctr("c.help.repos"); }
std::string packages_help() { return ctr("c.help.packages"); }
std::string repo_help() { return ctr("c.help.repo"); }
std::string info_help() { return ctr("c.help.info"); }

bool wants_help(const std::vector<std::string>& args) {
  bool literal = false;
  for (const auto& a : args) {
    if (literal) continue;
    if (a == "--") {
      literal = true;
    } else if (a == "-h" || a == "--help") {
      return true;
    }
  }
  return false;
}

std::string trim_ws(std::string s) {
  std::size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  std::size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string lower_ascii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool is_yes(const std::string& s) {
  std::string v = lower_ascii(trim_ws(s));
  return v == "y" || v == "yes";
}

bool read_line(const std::string& prompt, std::string* line) {
  std::cerr << prompt;
  std::cerr.flush();
  if (!std::getline(std::cin, *line)) return false;
  if (!line->empty() && line->back() == '\r') line->pop_back();
  return true;
}

Global prescan(const std::vector<std::string>& argv, std::vector<std::string>* rest) {
  Global g;
  bool literal = false;
  for (std::size_t i = 0; i < argv.size(); ++i) {
    const std::string& a = argv[i];
    if (literal) {
      rest->push_back(a);
      continue;
    }
    if (a == "--") {
      literal = true;
      rest->push_back(a);
      continue;
    }
    auto take_value = [&](const std::string& opt, std::string* out) -> bool {
      if (i + 1 >= argv.size()) {
        g.error = ctrf("c.err.value", opt);
        return false;
      }
      *out = argv[++i];
      return true;
    };
    if (a == "--server" || a == "-s") {
      if (!take_value(a, &g.server)) break;
    } else if (a.rfind("--server=", 0) == 0) {
      g.server = a.substr(9);
    } else if (a == "--config" || a == "-c") {
      if (!take_value(a, &g.config_path)) break;
    } else if (a.rfind("--config=", 0) == 0) {
      g.config_path = a.substr(9);
    } else if (a == "--lang") {
      if (!take_value("--lang", &g.lang)) break;
    } else if (a.rfind("--lang=", 0) == 0) {
      g.lang = a.substr(7);
    } else if (a == "--json") {
      g.json = true;
    } else if (a == "--no-notify") {
      g.no_notify = true;
      g.notify = false;
    } else if (a == "--quiet" || a == "-q") {
      g.quiet = true;
    } else if (a == "--non-interactive" || a == "--script") {
      g.non_interactive = true;
    } else if (a == "--show-unchanged") {
      g.show_unchanged = true;
      g.show_unchanged_set = true;
    } else if (a == "--version" || a == "-V") {
      g.version = true;
    } else {
      rest->push_back(a);
    }
  }
  return g;
}

Parsed parse_args(const std::vector<std::string>& args,
                  const std::map<std::string, bool>& spec) {
  Parsed out;
  bool literal = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (literal) {
      out.pos.push_back(a);
      continue;
    }
    if (a == "--") {
      literal = true;
      continue;
    }
    if (a.size() > 2 && a[0] == '-' && a[1] == '-') {
      std::string name = a;
      bool has_value = false;
      std::string value;
      std::size_t eq = a.find('=');
      if (eq != std::string::npos) {
        name = a.substr(0, eq);
        value = a.substr(eq + 1);
        has_value = true;
      }
      auto it = spec.find(name);
      if (it == spec.end()) {
        out.error = ctrf("c.err.unknown_opt", name);
        return out;
      }
      if (it->second) {
        if (!has_value) {
          if (i + 1 >= args.size()) {
            out.error = ctrf("c.err.value", name);
            return out;
          }
          value = args[++i];
        }
        out.opts[name].push_back(value);
      } else {
        if (has_value) {
          out.error = ctrf("c.err.opt_no_value", name);
          return out;
        }
        out.opts[name].push_back("");
      }
    } else if (a.size() > 1 && a[0] == '-') {
      out.error = ctrf("c.err.unknown_opt", a);
      return out;
    } else {
      out.pos.push_back(a);
    }
  }
  return out;
}

std::string encode_path_segment(const std::string& s) { return url_encode(s); }

void emit_error_json(const ApiError& e, std::ostream& os) {
  web::Json err = web::Json::object();
  err["code"] = web::Json::string(e.code.empty() ? "error" : e.code);
  err["message"] = web::Json::string(e.message.empty() ? ctr("c.err.request_failed") : e.message);
  if (e.status > 0) err["status"] = web::Json::integer(e.status);
  web::Json root = web::Json::object();
  root["error"] = std::move(err);
  os << root.dump() << "\n";
}

int report_error(const Global& g, const ApiError& e) {
  if (g.json) {
    emit_error_json(e, std::cerr);
  } else {
    if (!e.code.empty()) std::cerr << ctrf("c.err.api_code", e.code, e.message) << "\n";
    else std::cerr << ctrf("c.err.api", e.message) << "\n";
  }
  if (e.transport) return kNetwork;
  if (e.code == "ack_required" || e.code == "confirmation_required") {
    return kConfirm;
  }
  if (e.code == "preview_blocked") return kBlocked;
  return kApi;
}

int usage_error(const Global& g, const std::string& msg) {
  if (g.json) {
    ApiError e;
    e.code = "usage_error";
    e.message = msg;
    emit_error_json(e, std::cerr);
  } else {
    std::cerr << ctrf("c.err.usage", msg) << "\n";
    std::cerr << ctr("c.err.run_help") << "\n";
  }
  return kUsage;
}

void emit_json(const web::Json& value, std::ostream& out) {
  out << value.dump() << "\n";
}

struct ManageItem {
  std::string type;
  std::string name;
  std::string version;
};

bool can_prompt(const Global& g) {
  return !g.non_interactive && ::isatty(STDIN_FILENO) != 0;
}

std::string expand_tilde_path(const std::string& raw) {
  if (raw.size() >= 1 && raw[0] == '~' && (raw.size() == 1 || raw[1] == '/')) {
    const char* home = std::getenv("HOME");
    if (home && *home) return std::string(home) + raw.substr(1);
  }
  return raw;
}

std::vector<std::string> split_tokens(std::string raw) {
  for (char& c : raw) {
    if (c == ',' || c == '\t' || c == '\n' || c == '\r') c = ' ';
  }
  std::vector<std::string> out;
  std::istringstream is(raw);
  std::string tok;
  while (is >> tok) out.push_back(tok);
  return out;
}

constexpr int kInlineWindow = 10;

struct TerminalRaw {
  termios saved{};
  bool active = false;
  TerminalRaw() {
    if (tcgetattr(STDIN_FILENO, &saved) != 0) return;
    termios raw = saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_iflag &= ~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    active = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
  }
  ~TerminalRaw() {
    if (active) tcsetattr(STDIN_FILENO, TCSANOW, &saved);
  }
};

struct CursorGuard {
  bool hidden = false;
  explicit CursorGuard(bool h) : hidden(h) {
    if (hidden) std::cerr << "\x1b[?25l";
  }
  ~CursorGuard() {
    if (hidden) std::cerr << "\x1b[?25h";
  }
};

enum class KeyKind { Up, Down, Enter, Backspace, Esc, Cancel, Char, Ignore };

struct KeyEvent {
  KeyKind kind = KeyKind::Cancel;
  char ch = 0;
};

int read_byte() {
  unsigned char b = 0;
  while (true) {
    ssize_t n = ::read(STDIN_FILENO, &b, 1);
    if (n == 1) return b;
    if (n < 0 && errno == EINTR) continue;
    return -1;
  }
}

KeyEvent read_key() {
  int first = read_byte();
  if (first < 0) return {KeyKind::Cancel, 0};
  unsigned char c = static_cast<unsigned char>(first);
  if (c == 0x1b) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    timeval tv{0, 20000};
    if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv) <= 0) {
      return {KeyKind::Esc, 0};
    }
    int second = read_byte();
    if (second < 0) return {KeyKind::Esc, 0};
    unsigned char b = static_cast<unsigned char>(second);
    if (b == '[' || b == 'O') {
      // Consume the complete CSI/SS3 sequence so leftover bytes cannot leak
      // into the query as text.  A/B (including modified arrows) map to
      // Up/Down; unsupported sequences are ignored instead of canceling.
      unsigned char final = 0;
      bool complete = false;
      for (int i = 0; i < 32; ++i) {
        int next = read_byte();
        if (next < 0) return {KeyKind::Cancel, 0};
        unsigned char ch = static_cast<unsigned char>(next);
        if (ch >= 0x40 && ch <= 0x7e) {
          final = ch;
          complete = true;
          break;
        }
      }
      if (!complete) return {KeyKind::Ignore, 0};
      if (final == 'A') return {KeyKind::Up, 0};
      if (final == 'B') return {KeyKind::Down, 0};
      return {KeyKind::Ignore, 0};
    }
    return {KeyKind::Esc, 0};
  }
  if (c == '\r' || c == '\n') return {KeyKind::Enter, 0};
  if (c == 127 || c == 8) return {KeyKind::Backspace, 0};
  if (c == 3 || c == 4) return {KeyKind::Cancel, 0};
  if (c == 16) return {KeyKind::Up, 0};
  if (c == 14) return {KeyKind::Down, 0};
  if (c >= 32) return {KeyKind::Char, static_cast<char>(c)};
  return {KeyKind::Cancel, 0};
}

bool is_numeric_query(const std::string& q) {
  bool digit = false;
  for (char c : q) {
    if (c >= '0' && c <= '9') digit = true;
    else if (c != ',' && c != ' ' && c != '\t') return false;
  }
  return digit;
}

bool parse_numeric_indices(const std::string& q, std::size_t count,
                           std::vector<int>* out) {
  out->clear();
  std::vector<bool> seen(count, false);
  for (const auto& tok : split_tokens(q)) {
    try {
      std::size_t pos = 0;
      int n = std::stoi(tok, &pos);
      if (pos != tok.size() || n < 1 || n > static_cast<int>(count)) return false;
      if (!seen[static_cast<std::size_t>(n - 1)]) {
        seen[static_cast<std::size_t>(n - 1)] = true;
        out->push_back(n - 1);
      }
    } catch (...) {
      return false;
    }
  }
  return !out->empty();
}

bool contains_ci(const std::string& hay, const std::string& needle) {
  if (needle.empty()) return true;
  if (needle.size() > hay.size()) return false;
  auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
  std::string h;
  std::string n;
  h.reserve(hay.size());
  n.reserve(needle.size());
  for (unsigned char c : hay) h.push_back(lower(c));
  for (unsigned char c : needle) n.push_back(lower(c));
  return h.find(n) != std::string::npos;
}

int codepoint_width(unsigned cp) {
  if (cp == 0 || cp < 32 || (cp >= 0x7f && cp < 0xa0)) return 0;
  if (cp >= 0x1100 &&
      (cp <= 0x115f || cp == 0x2329 || cp == 0x232a ||
       (cp >= 0x2e80 && cp <= 0xa4cf && cp != 0x303f) ||
       (cp >= 0xac00 && cp <= 0xd7a3) || (cp >= 0xf900 && cp <= 0xfaff) ||
       (cp >= 0xfe10 && cp <= 0xfe19) || (cp >= 0xfe30 && cp <= 0xfe6f) ||
       (cp >= 0xff00 && cp <= 0xff60) || (cp >= 0xffe0 && cp <= 0xffe6) ||
       (cp >= 0x1f300 && cp <= 0x1f64f) || (cp >= 0x1f900 && cp <= 0x1f9ff) ||
       (cp >= 0x20000 && cp <= 0x3fffd))) {
    return 2;
  }
  return 1;
}

std::string fit_display(const std::string& s, int max_cols) {
  if (max_cols <= 1) return "";
  int cols = 0;
  std::string out;
  for (std::size_t i = 0; i < s.size();) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    std::size_t len = 1;
    unsigned cp = c;
    if ((c & 0xe0) == 0xc0 && i + 1 < s.size()) {
      len = 2;
      cp = ((c & 0x1f) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3f);
    } else if ((c & 0xf0) == 0xe0 && i + 2 < s.size()) {
      len = 3;
      cp = ((c & 0x0f) << 12) |
           ((static_cast<unsigned char>(s[i + 1]) & 0x3f) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3f);
    } else if ((c & 0xf8) == 0xf0 && i + 3 < s.size()) {
      len = 4;
      cp = ((c & 0x07) << 18) |
           ((static_cast<unsigned char>(s[i + 1]) & 0x3f) << 12) |
           ((static_cast<unsigned char>(s[i + 2]) & 0x3f) << 6) |
           (static_cast<unsigned char>(s[i + 3]) & 0x3f);
    }
    int w = codepoint_width(cp);
    if (cols + w > max_cols - 1) {
      out += "…";
      break;
    }
    out.append(s, i, len);
    cols += w;
    i += len;
  }
  return out;
}

int terminal_columns() {
  winsize ws{};
  if (ioctl(STDERR_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 20) return ws.ws_col;
  return 80;
}

// Returns 0 on selection, 1 on cancel, -1 when raw terminal mode is not
// available (the caller then falls back to the numbered line prompt).
int inline_select(const std::string& title, const std::vector<std::string>& labels,
                  bool multi, std::vector<int>* chosen_out) {
  if (labels.empty() || !::isatty(STDIN_FILENO)) return -1;
  TerminalRaw raw;
  if (!raw.active) return -1;
  CursorGuard cursor_guard(true);

  const int width = terminal_columns();
  const int total_lines = 4 + kInlineWindow;
  std::vector<bool> marked(labels.size(), false);
  std::vector<int> filtered;
  std::string query;
  int cursor = 0;
  int scroll = 0;
  bool printed = false;

  auto draw = [&]() {
    filtered.clear();
    const bool numeric = is_numeric_query(query);
    for (std::size_t i = 0; i < labels.size(); ++i) {
      if (numeric || query.empty() || contains_ci(labels[i], query)) {
        filtered.push_back(static_cast<int>(i));
      }
    }
    if (filtered.empty()) {
      cursor = 0;
    } else {
      if (cursor < 0) cursor = 0;
      if (cursor >= static_cast<int>(filtered.size())) {
        cursor = static_cast<int>(filtered.size()) - 1;
      }
    }
    if (cursor < scroll) scroll = cursor;
    if (cursor >= scroll + kInlineWindow) scroll = cursor - kInlineWindow + 1;
    const int max_scroll = std::max(0, static_cast<int>(filtered.size()) - kInlineWindow);
    if (scroll > max_scroll) scroll = max_scroll;
    if (scroll < 0) scroll = 0;

    std::vector<std::string> lines;
    lines.reserve(static_cast<std::size_t>(total_lines));
    lines.push_back("\x1b[1m" + fit_display(title, width) + "\x1b[0m");
    const std::string hint =
        multi ? ctr("c.prompt.hint_multi") : ctr("c.prompt.hint_single");
    lines.push_back("\x1b[2m" + fit_display(hint, width) + "\x1b[0m");
    std::string status;
    int selected_count = 0;
    if (multi) {
      for (bool b : marked) {
        if (b) ++selected_count;
      }
    }
    if (query.empty()) {
      if (multi) {
        status = ctrf("c.prompt.selected_count", selected_count, labels.size());
      } else {
        status = ctrf("c.prompt.total_count", labels.size());
      }
    } else if (is_numeric_query(query)) {
      status = ctrf("c.prompt.query_number", query);
      if (multi) {
        status += " · " + ctrf("c.prompt.selected_count", selected_count, labels.size());
      }
    } else {
      status = ctrf("c.prompt.query_filter", query);
      if (multi) {
        status += " · " + ctrf("c.prompt.selected_count", selected_count, labels.size());
      }
    }
    lines.push_back(fit_display(status, width));
    for (int row = 0; row < kInlineWindow; ++row) {
      const int fi = scroll + row;
      if (fi >= static_cast<int>(filtered.size())) {
        if (fi == 0 && filtered.empty() && !query.empty()) {
          lines.push_back(fit_display(ctr("c.prompt.no_match"), width));
        } else {
          lines.push_back("");
        }
        continue;
      }
      const int idx = filtered[static_cast<std::size_t>(fi)];
      std::string line = (fi == cursor) ? "> " : "  ";
      if (multi) line += marked[static_cast<std::size_t>(idx)] ? "[x] " : "[ ] ";
      line += std::to_string(idx + 1) + ") " + labels[static_cast<std::size_t>(idx)];
      line = fit_display(line, width);
      if (fi == cursor) line = "\x1b[36m" + line + "\x1b[0m";
      lines.push_back(std::move(line));
    }
    std::string footer;
    if (filtered.empty()) {
      footer = ctr("c.prompt.no_match");
    } else {
      const int lo = scroll + 1;
      const int hi = std::min(static_cast<int>(filtered.size()), scroll + kInlineWindow);
      footer = ctrf("c.prompt.window", lo, hi, filtered.size());
    }
    lines.push_back("\x1b[2m" + fit_display(footer, width) + "\x1b[0m");

    if (printed) std::cerr << "\x1b[" << total_lines << "A";
    for (const auto& line : lines) std::cerr << "\r\x1b[2K" << line << "\n";
    printed = true;
    std::cerr.flush();
  };

  auto clear_menu = [&]() {
    if (!printed) return;
    std::cerr << "\x1b[" << total_lines << "A";
    for (int i = 0; i < total_lines; ++i) {
      std::cerr << "\r\x1b[2K";
      if (i + 1 < total_lines) std::cerr << "\n";
    }
    std::cerr << "\x1b[" << (total_lines - 1) << "A";
    printed = false;
    std::cerr.flush();
  };

  auto finish = [&](int rc, const std::vector<int>& chosen) -> int {
    clear_menu();
    if (rc == 0 && !chosen.empty()) {
      std::string text;
      for (std::size_t i = 0; i < chosen.size(); ++i) {
        if (i) text += ", ";
        text += labels[static_cast<std::size_t>(chosen[i])];
      }
      std::cerr << fit_display(ctrf("c.prompt.selected", text), width) << "\n";
      std::cerr.flush();
    }
    return rc;
  };

  draw();
  while (true) {
    KeyEvent key = read_key();
    if (key.kind == KeyKind::Ignore) continue;
    if (key.kind == KeyKind::Cancel) return finish(1, {});
    if (key.kind == KeyKind::Esc) {
      if (!query.empty()) {
        query.clear();
        cursor = 0;
        scroll = 0;
        draw();
        continue;
      }
      return finish(1, {});
    }
    if (key.kind == KeyKind::Up) {
      if (!filtered.empty()) {
        cursor = (cursor - 1 + static_cast<int>(filtered.size())) %
                 static_cast<int>(filtered.size());
        draw();
      }
      continue;
    }
    if (key.kind == KeyKind::Down) {
      if (!filtered.empty()) {
        cursor = (cursor + 1) % static_cast<int>(filtered.size());
        draw();
      }
      continue;
    }
    if (key.kind == KeyKind::Backspace) {
      if (!query.empty()) {
        while (!query.empty()) {
          const unsigned char last = static_cast<unsigned char>(query.back());
          query.pop_back();
          if ((last & 0xc0) != 0x80) break;
        }
        cursor = 0;
        scroll = 0;
        draw();
      }
      continue;
    }
    if (key.kind == KeyKind::Char) {
      if (multi && key.ch == ' ') {
        if (!filtered.empty()) {
          const int idx = filtered[static_cast<std::size_t>(cursor)];
          marked[static_cast<std::size_t>(idx)] =
              !marked[static_cast<std::size_t>(idx)];
          draw();
        }
        continue;
      }
      if (static_cast<unsigned char>(key.ch) >= 32) {
        query.push_back(key.ch);
        cursor = 0;
        scroll = 0;
        draw();
      }
      continue;
    }
    if (key.kind == KeyKind::Enter) {
      if (!query.empty() && is_numeric_query(query)) {
        std::vector<int> nums;
        if (parse_numeric_indices(query, labels.size(), &nums) &&
            (multi || nums.size() == 1)) {
          *chosen_out = std::move(nums);
          return finish(0, *chosen_out);
        }
        std::cerr << "\a";
        continue;
      }
      if (filtered.empty()) {
        std::cerr << "\a";
        continue;
      }
      if (!multi) {
        *chosen_out = {filtered[static_cast<std::size_t>(cursor)]};
        return finish(0, *chosen_out);
      }
      chosen_out->clear();
      for (std::size_t i = 0; i < labels.size(); ++i) {
        if (marked[i]) chosen_out->push_back(static_cast<int>(i));
      }
      if (chosen_out->empty()) {
        chosen_out->push_back(filtered[static_cast<std::size_t>(cursor)]);
      }
      return finish(0, *chosen_out);
    }
  }
}

bool prompt_choice_numbered(const Global& g, const std::string& title,
                            const std::vector<std::string>& labels, int* out) {
  (void)g;
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    return false;
  }
  std::cerr << "\n" << title << "\n";
  for (std::size_t i = 0; i < labels.size(); ++i) {
    std::cerr << "  " << (i + 1) << ") " << labels[i] << "\n";
  }
  while (true) {
    std::string line;
    if (!read_line(ctr("c.prompt.select") + " [1-" + std::to_string(labels.size()) + "]: ",
                   &line)) {
      std::cerr << "\n";
      return false;
    }
    std::string v = trim_ws(line);
    if (v == "q" || v == "Q") return false;
    try {
      std::size_t pos = 0;
      int n = std::stoi(v, &pos);
      if (pos == v.size() && n >= 1 && n <= static_cast<int>(labels.size())) {
        *out = n - 1;
        return true;
      }
    } catch (...) {
    }
    std::cerr << ctr("c.prompt.invalid") << "\n";
  }
}

bool prompt_multi_choice_numbered(const Global& g, const std::string& title,
                                  const std::vector<std::string>& labels,
                                  std::vector<int>* out) {
  (void)g;
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    return false;
  }
  std::cerr << "\n" << title << "\n";
  for (std::size_t i = 0; i < labels.size(); ++i) {
    std::cerr << "  " << (i + 1) << ") " << labels[i] << "\n";
  }
  while (true) {
    std::string line;
    if (!read_line(ctr("c.prompt.multi") + ": ", &line)) {
      std::cerr << "\n";
      return false;
    }
    std::string v = trim_ws(line);
    if (v.empty() || v == "q" || v == "Q") return false;
    out->clear();
    std::vector<bool> seen(labels.size(), false);
    bool bad = false;
    if (v == "all" || v == "*") {
      for (std::size_t i = 0; i < labels.size(); ++i) out->push_back(static_cast<int>(i));
      return true;
    }
    for (const auto& tok : split_tokens(v)) {
      try {
        std::size_t pos = 0;
        int n = std::stoi(tok, &pos);
        if (pos != tok.size() || n < 1 || n > static_cast<int>(labels.size())) {
          bad = true;
          break;
        }
        if (!seen[static_cast<std::size_t>(n - 1)]) {
          seen[static_cast<std::size_t>(n - 1)] = true;
          out->push_back(n - 1);
        }
      } catch (...) {
        bad = true;
        break;
      }
    }
    if (!bad && !out->empty()) return true;
    std::cerr << ctr("c.prompt.invalid") << "\n";
  }
}

bool prompt_choice(const Global& g, const std::string& title,
                   const std::vector<std::string>& labels, int* out) {
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    return false;
  }
  std::vector<int> chosen;
  const int rc = inline_select(title, labels, false, &chosen);
  if (rc == 0 && !chosen.empty()) {
    *out = chosen.front();
    return true;
  }
  if (rc == 1) return false;
  return prompt_choice_numbered(g, title, labels, out);
}

bool prompt_multi_choice(const Global& g, const std::string& title,
                         const std::vector<std::string>& labels, std::vector<int>* out) {
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    return false;
  }
  std::vector<int> chosen;
  const int rc = inline_select(title, labels, true, &chosen);
  if (rc == 0 && !chosen.empty()) {
    *out = std::move(chosen);
    return true;
  }
  if (rc == 1) return false;
  return prompt_multi_choice_numbered(g, title, labels, out);
}

bool prompt_text(const std::string& label, const std::string& fallback, std::string* out) {
  std::string shown = label;
  if (!fallback.empty()) shown += " [" + fallback + "]";
  shown += ": ";
  std::string line;
  if (!read_line(shown, &line)) {
    std::cerr << "\n";
    return false;
  }
  line = trim_ws(line);
  *out = line.empty() ? fallback : line;
  return true;
}

bool prompt_file_paths(std::vector<std::string>* paths) {
  std::string raw;
  if (!prompt_text(ctr("c.prompt.files"), "", &raw) || raw.empty()) return false;
  for (const auto& tok : split_tokens(raw)) paths->push_back(expand_tilde_path(tok));
  return !paths->empty();
}

bool choose_upload(const Api& api, const Global& g, std::string* id, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/uploads", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> ids;
  std::vector<std::string> labels;
  const web::Json* arr = root.find("uploads");
  if (arr && arr->is_array()) {
    for (const auto& u : arr->as_array()) {
      if (!u.is_object()) continue;
      std::string uid = jstr(u, "id");
      if (uid.empty()) continue;
      const web::Json* pinned = u.find("target_pinned");
      std::string target = target_string(pinned && pinned->is_object() ? *pinned : web::Json());
      if (target.empty()) target = "-";
      std::string label = uid + "  " + jstr(u, "created_at") + "  " +
                          status_label(jstr(u, "status")) + "  " + target;
      if (!jstr(u, "sync").empty()) label += "  " + jstr(u, "sync");
      ids.push_back(uid);
      labels.push_back(std::move(label));
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.uploads.none") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.upload"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *id = ids[static_cast<std::size_t>(idx)];
  return true;
}

bool choose_preview(const Api& api, const Global& g, std::string* id, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/previews", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> ids;
  std::vector<std::string> labels;
  const web::Json* arr = root.find("previews");
  if (arr && arr->is_array()) {
    for (const auto& pv : arr->as_array()) {
      if (!pv.is_object()) continue;
      std::string pid = jstr(pv, "id");
      if (pid.empty()) continue;
      const web::Json* t = pv.find("target");
      std::string target = target_string(t && t->is_object() ? *t : web::Json());
      std::string status = jbool(pv, "blocked") ? ctr("c.blocked") : ctr("c.ready");
      ids.push_back(pid);
      labels.push_back(pid + "  " + jstr(pv, "upload_id") + "  " + target + "  " + status);
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.preview"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *id = ids[static_cast<std::size_t>(idx)];
  return true;
}

bool choose_job(const Api& api, const Global& g, std::string* id, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/jobs", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> ids;
  std::vector<std::string> labels;
  const web::Json* arr = root.find("jobs");
  if (arr && arr->is_array()) {
    for (const auto& job : arr->as_array()) {
      if (!job.is_object()) continue;
      std::string jid = jstr(job, "id");
      if (jid.empty()) continue;
      ids.push_back(jid);
      labels.push_back(jid + "  " + job_kind_label(jstr(job, "kind")) + "  " +
                       job_state_label(jstr(job, "state")) + "  " + jstr(job, "created_at"));
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.job"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *id = ids[static_cast<std::size_t>(idx)];
  return true;
}

bool choose_target(const Api& api, const Global& g, TargetSpec* out, bool allow_auto, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/repos", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> labels;
  std::vector<TargetSpec> targets;
  if (allow_auto) {
    labels.push_back(ctr("c.prompt.use_auto"));
    targets.emplace_back();
  }
  const web::Json* repos = root.find("repos");
  if (repos && repos->is_array()) {
    for (const auto& r : repos->as_array()) {
      if (!r.is_object() || !jstr(r, "error").empty()) continue;
      std::string name = jstr(r, "name");
      const web::Json* dists = r.find("distributions");
      if (!dists || !dists->is_array()) continue;
      for (const auto& d : dists->as_array()) {
        std::string codename = jstr(d, "codename");
        if (codename.empty()) continue;
        auto comps = jstrs(d, "components");
        if (comps.empty()) comps.push_back("main");
        for (const auto& comp : comps) {
          TargetSpec t;
          t.specified = true;
          t.repo = name;
          t.codename = codename;
          t.component = comp;
          labels.push_back(name + " / " + codename + " / " + comp);
          targets.push_back(std::move(t));
        }
      }
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.target"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *out = targets[static_cast<std::size_t>(idx)];
  return true;
}

bool choose_repo(const Api& api, const Global& g, std::string* name_out, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/repos", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> labels;
  const web::Json* repos = root.find("repos");
  if (repos && repos->is_array()) {
    for (const auto& r : repos->as_array()) {
      if (!r.is_object() || !jstr(r, "error").empty()) continue;
      std::string name = jstr(r, "name");
      if (!name.empty()) labels.push_back(name);
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.prompt.no_choices") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.repo"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *name_out = labels[static_cast<std::size_t>(idx)];
  return true;
}

bool choose_sync(const Api& api, const Global& g, std::string* name_out, int* rc) {
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/sync", &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  std::vector<std::string> labels;
  const web::Json* jobs = root.find("jobs");
  if (jobs && jobs->is_array()) {
    for (const auto& job : jobs->as_array()) {
      if (!job.is_object()) continue;
      std::string name = jstr(job, "name");
      if (name.empty()) continue;
      auto pkgs = jstrs(job, "packages");
      labels.push_back(name + "  " + jstr(job, "uri") + "  " + jstr(job, "suite") + "  (" +
                       std::to_string(pkgs.size()) + ")");
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.sync.none") << "\n";
    *rc = kConfirm;
    return false;
  }
  int idx = -1;
  if (!prompt_choice(g, ctr("c.prompt.sync"), labels, &idx)) {
    *rc = kConfirm;
    return false;
  }
  *name_out = labels[static_cast<std::size_t>(idx)].substr(
      0, labels[static_cast<std::size_t>(idx)].find("  "));
  return true;
}

bool choose_package_items(const Api& api, const Global& g, const TargetSpec& target,
                          std::vector<ManageItem>* items_out, int* rc) {
  std::string path = "/api/v1/repos/" + encode_path_segment(target.repo) + "/" +
                     encode_path_segment(target.codename) + "/";
  if (!target.component.empty()) path += encode_path_segment(target.component) + "/";
  path += "packages";
  web::Json root;
  ApiError err;
  if (!api.get(path, &root, &err)) {
    *rc = report_error(g, err);
    return false;
  }
  const web::Json* arr = root.find("items");
  std::vector<ManageItem> items;
  std::vector<std::string> labels;
  if (arr && arr->is_array()) {
    for (const auto& it : arr->as_array()) {
      if (!it.is_object()) continue;
      ManageItem item;
      item.type = jbool(it, "source") ? "source" : "deb";
      item.name = jstr(it, "name");
      item.version = jstr(it, "version");
      if (item.name.empty()) continue;
      std::string label = item.name + "  " + item.version + "  " +
                          std::string(jbool(it, "source") ? ctr("c.source") : ctr("c.binary"));
      const auto archs = jstrs(it, "archs");
      if (!archs.empty()) label += "  [" + join(archs, ",") + "]";
      items.push_back(std::move(item));
      labels.push_back(std::move(label));
    }
  }
  if (labels.empty()) {
    std::cerr << ctr("c.packages.none") << "\n";
    *rc = kConfirm;
    return false;
  }

  std::vector<int> candidates;
  while (true) {
    std::string raw_names;
    if (!prompt_text(ctr("c.prompt.package_name"), "", &raw_names)) {
      *rc = kConfirm;
      return false;
    }
    if (raw_names.empty()) {
      candidates.resize(labels.size());
      for (std::size_t i = 0; i < labels.size(); ++i) candidates[i] = static_cast<int>(i);
      break;
    }
    candidates.clear();
    std::vector<bool> seen(labels.size(), false);
    bool ok = true;
    const std::vector<std::string> tokens = split_tokens(raw_names);
    if (tokens.empty()) {
      std::cerr << ctrf("c.prompt.package_no_match", raw_names) << "\n";
      continue;
    }
    for (const auto& token : tokens) {
      std::vector<int> exact;
      std::vector<int> prefix;
      std::vector<int> substr;
      auto lower = [](const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
        return out;
      };
      const std::string needle = lower(token);
      for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string name = lower(items[i].name);
        if (name == needle) exact.push_back(static_cast<int>(i));
        else if (name.rfind(needle, 0) == 0) prefix.push_back(static_cast<int>(i));
        else if (name.find(needle) != std::string::npos) substr.push_back(static_cast<int>(i));
      }
      const std::vector<int>& matches =
          !exact.empty() ? exact : (!prefix.empty() ? prefix : substr);
      if (matches.empty()) {
        std::cerr << ctrf("c.prompt.package_no_match", token) << "\n";
        ok = false;
        break;
      }
      for (int idx : matches) {
        if (!seen[static_cast<std::size_t>(idx)]) {
          seen[static_cast<std::size_t>(idx)] = true;
          candidates.push_back(idx);
        }
      }
    }
    if (ok) break;
  }

  std::vector<int> selected;
  if (candidates.size() == 1) {
    selected = candidates;
    std::cerr << ctrf("c.prompt.selected", labels[static_cast<std::size_t>(selected.front())])
              << "\n";
  } else {
    std::vector<std::string> sublabels;
    sublabels.reserve(candidates.size());
    for (int idx : candidates) sublabels.push_back(labels[static_cast<std::size_t>(idx)]);
    std::vector<int> subchosen;
    if (!prompt_multi_choice(g, ctr("c.prompt.packages_item"), sublabels, &subchosen)) {
      *rc = kConfirm;
      return false;
    }
    for (int idx : subchosen) {
      if (idx >= 0 && idx < static_cast<int>(candidates.size())) {
        selected.push_back(candidates[static_cast<std::size_t>(idx)]);
      }
    }
  }
  for (int idx : selected) {
    if (idx >= 0 && idx < static_cast<int>(items.size())) {
      items_out->push_back(items[static_cast<std::size_t>(idx)]);
    }
  }
  return !items_out->empty();
}

JobWaitOptions wait_options(const Global& g) {
  JobWaitOptions o;
  o.quiet = g.quiet || g.json;
  o.progress_on_tty = !o.quiet;
  o.stream_log = !o.quiet;
  o.log = &std::cerr;
  return o;
}

bool parse_target(const Parsed& args, TargetSpec* out, std::string* err) {
  bool has_target = args.has("--target");
  bool has_repo = args.has("--repo");
  bool has_codename = args.has("--codename");
  bool has_component = args.has("--component");
  *out = TargetSpec{};
  if (has_target) {
    if (has_repo || has_codename || has_component) {
      *err = ctr("c.err.target_both");
      return false;
    }
    std::string raw = args.get("--target");
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (true) {
      std::size_t bar = raw.find('|', pos);
      parts.push_back(raw.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
      if (bar == std::string::npos) break;
      pos = bar + 1;
    }
    if ((parts.size() != 2 && parts.size() != 3) || parts[0].empty() || parts[1].empty()) {
      *err = ctr("c.err.target_format");
      return false;
    }
    out->specified = true;
    out->repo = parts[0];
    out->codename = parts[1];
    out->component = parts.size() == 3 ? parts[2] : "";
    return true;
  }
  if (!has_repo && !has_codename && !has_component) return true;
  if (!has_repo || !has_codename) {
    *err = ctr("c.err.repo_pair");
    return false;
  }
  out->specified = true;
  out->repo = args.get("--repo");
  out->codename = args.get("--codename");
  out->component = args.get("--component");
  if (out->repo.empty() || out->codename.empty()) {
    *err = ctr("c.err.repo_empty");
    return false;
  }
  return true;
}

web::Json target_json(const TargetSpec& t) {
  web::Json o = web::Json::object();
  o["repo"] = web::Json::string(t.repo);
  o["codename"] = web::Json::string(t.codename);
  o["component"] = web::Json::string(t.component);
  return o;
}

std::string target_pipe(const TargetSpec& t) {
  return t.repo + "|" + t.codename + "|" + t.component;
}

bool parse_sets(const std::string& raw, std::vector<std::size_t>* out, std::string* err) {
  out->clear();
  if (raw.empty()) {
    *err = ctr("c.err.sets_empty");
    return false;
  }
  std::size_t pos = 0;
  while (pos <= raw.size()) {
    std::size_t comma = raw.find(',', pos);
    std::string part = trim_ws(raw.substr(pos, comma == std::string::npos ? std::string::npos
                                                                          : comma - pos));
    if (part.empty() || part.find_first_not_of("0123456789") != std::string::npos) {
      *err = ctr("c.err.sets_format");
      return false;
    }
    try {
      std::size_t value = std::stoull(part);
      out->push_back(value);
    } catch (...) {
      *err = ctr("c.err.sets_range");
      return false;
    }
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return true;
}

bool prepare_upload_files(const std::vector<std::string>& paths, std::vector<UploadFile>* out,
                          std::string* err) {
  if (paths.empty()) {
    *err = ctr("c.err.no_files");
    return false;
  }
  if (paths.size() > 64) {
    *err = ctr("c.err.too_many_files");
    return false;
  }
  for (const auto& raw : paths) {
    std::filesystem::path p(raw);
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) {
      *err = ctrf("c.err.file_not_found", raw);
      return false;
    }
    if (std::filesystem::is_directory(p, ec)) {
      *err = ctrf("c.err.file_directory", raw);
      return false;
    }
    if (!std::filesystem::is_regular_file(p, ec)) {
      *err = ctrf("c.err.file_regular", raw);
      return false;
    }
    std::uint64_t size = std::filesystem::file_size(p, ec);
    if (ec) {
      *err = ctrf("c.err.file_size", raw, ec.message());
      return false;
    }
    UploadFile f;
    f.path = p.string();
    f.filename = p.filename().string();
    f.size = size;
    if (f.filename.empty()) {
      *err = ctrf("c.err.file_name", raw);
      return false;
    }
    out->push_back(std::move(f));
  }
  return true;
}

bool upload_files(const Api& api, const Global& g, const std::vector<UploadFile>& files,
                  const TargetSpec& target, web::Json* response, ApiError* err) {
  std::vector<std::pair<std::string, std::string>> fields;
  if (target.specified) fields.emplace_back("target", target_pipe(target));
  std::uint64_t total_bytes = 0;
  for (const auto& f : files) total_bytes += f.size;
  if (!g.json && !g.quiet) {
    std::cerr << ctrf("c.progress.uploading_files", files.size(), human_bytes(total_bytes))
              << "\n";
  }
  bool show_progress = !g.quiet && !g.json && ::isatty(STDERR_FILENO);
  int last_pct = -1;
  auto progress = [&](std::uint64_t sent, std::uint64_t total) {
    if (!show_progress || total == 0) return;
    int pct = static_cast<int>((sent * 100) / total);
    if (pct == last_pct) return;
    last_pct = pct;
    std::cerr << "\r" << ctrf("c.progress.uploading", std::to_string(pct) + "%");
    std::cerr.flush();
  };
  bool ok = api.post_multipart("/api/v1/uploads", fields, files, response, err, progress);
  if (show_progress && last_pct >= 0) std::cerr << "\r\033[K";
  return ok;
}

bool do_upload_and_wait(const Api& api, const Global& g, const std::vector<UploadFile>& files,
                        const TargetSpec& target, web::Json* upload_id_out, web::Json* target_out,
                        web::Json* job_out, web::Json* detail_out, ApiError* err) {
  web::Json response;
  if (!upload_files(api, g, files, target, &response, err)) return false;
  std::string upload_id = jstr(response, "upload_id");
  std::string job_id = jstr(response, "job_id");
  if (upload_id.empty() || job_id.empty()) {
    err->code = "invalid_response";
    err->message = ctr("c.err.invalid_upload_response");
    return false;
  }
  *upload_id_out = web::Json::string(upload_id);
  if (const web::Json* t = response.find("target")) *target_out = *t;
  else *target_out = web::Json();
  if (!g.json && !g.quiet) {
    std::cerr << ctrf("c.progress.upload_started", upload_id) << "\n";
  }
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, job_out, err)) return false;
  if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), detail_out, err)) {
    return false;
  }
  return true;
}

bool create_preview(const Api& api, const std::string& upload_id, const TargetSpec& target,
                    const std::vector<std::size_t>& sets, bool use_sets, web::Json* out,
                    ApiError* err) {
  web::Json body = web::Json::object();
  if (target.specified) body["target"] = target_json(target);
  if (use_sets) {
    web::Json arr = web::Json::array();
    for (std::size_t idx : sets) arr.push_back(web::Json::uinteger(idx));
    body["sets"] = std::move(arr);
  }
  return api.post("/api/v1/uploads/" + encode_path_segment(upload_id) + "/previews", body, out,
                  err);
}

int stop_preview_gate(const Global& g, const web::Json& preview, int exit_code,
                      const std::string& code, const std::string& message) {
  if (g.json) {
    emit_json(preview, std::cout);
    ApiError e;
    e.code = code;
    e.message = message;
    emit_error_json(e, std::cerr);
  } else {
    std::cerr << ctrf("c.err.api", message) << "\n";
  }
  return exit_code;
}

int run_publish_flow(const Api& api, const Global& g, const web::Json& preview,
                     const PublishOptions& opts) {
  const bool blocked = jbool(preview, "blocked");
  if (g.json) {
    if (blocked) {
      return stop_preview_gate(g, preview, kBlocked, "preview_blocked",
                               ctr("c.err.preview_blocked"));
    }
    if (opts.dry_run) {
      emit_json(preview, std::cout);
      return kOk;
    }
  } else {
    print_preview(preview, g.show_unchanged, std::cout);
    if (blocked) {
      std::cerr << ctrf("c.err.api", ctr("c.err.preview_blocked")) << "\n";
      return kBlocked;
    }
    if (opts.dry_run) return kOk;
  }

  const web::Json* target_ptr = preview.find("target");
  const std::string codename = target_ptr && target_ptr->is_object()
                                   ? jstr(*target_ptr, "codename")
                                   : std::string{};
  const std::string target_text =
      target_ptr && target_ptr->is_object() ? target_string(*target_ptr)
                                           : "(" + ctr("c.unknown") + ")";
  const bool interactive = !g.non_interactive && ::isatty(STDIN_FILENO) != 0;

  bool ack = opts.ack;
  if (jbool(preview, "needs_ack") && !ack) {
    if (interactive) {
      std::string answer;
      if (!read_line(ctr("c.confirm.ack_prompt"), &answer) ||
          !is_yes(answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  ctr("c.err.publish_canceled_ack"));
      }
      ack = true;
    } else {
      return stop_preview_gate(g, preview, kConfirm, "ack_required",
                                ctr("c.err.ack_required"));
    }
  }

  std::string typed = opts.has_typed ? opts.typed : "";
  if (jbool(preview, "replace")) {
    if (!opts.has_typed && interactive) {
      std::string answer;
      if (!read_line(ctrf("c.confirm.replace_prompt", codename), &answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  ctr("c.err.replace_canceled"));
      }
      typed = trim_ws(answer);
    }
    if (typed != codename) {
      std::string msg = typed.empty() ? ctrf("c.err.replace_hint", codename)
                                      : ctrf("c.err.replace_mismatch", codename);
      return stop_preview_gate(g, preview, kConfirm, "confirmation_required", msg);
    }
  }

  if (!opts.yes) {
    if (interactive) {
      std::string answer;
      if (!read_line(ctrf("c.confirm.publish_prompt", target_text), &answer) ||
          !is_yes(answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  ctr("c.err.publish_canceled"));
      }
    } else {
      return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                ctr("c.err.yes_required"));
    }
  }

  web::Json body = web::Json::object();
  body["ack"] = web::Json::boolean(ack);
  if (opts.has_typed || !typed.empty()) body["typed"] = web::Json::string(typed);
  const std::string preview_id = jstr(preview, "id");
  web::Json pub;
  ApiError err;
  if (!api.post("/api/v1/previews/" + encode_path_segment(preview_id) + "/publish", body, &pub,
                &err)) {
    return report_error(g, err);
  }
  const std::string job_id = jstr(pub, "job_id");
  if (job_id.empty()) {
    ApiError e;
    e.code = "invalid_response";
    e.message = ctr("c.err.invalid_publish_response");
    return report_error(g, e);
  }
  if (!g.json && !g.quiet) std::cerr << ctr("c.progress.publishing") << "\n";
  web::Json job;
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, &job, &err)) {
    if (g.notify) {
      desktop_notify(ctr("c.notify.publish_failed"), target_text + ": " + err.message, true);
    }
    return report_error(g, err);
  }
  if (g.notify) {
    desktop_notify(ctr("c.notify.publish_complete"),
                   ctrf("c.notify.publish_complete_body",
                        jstr(pub, "upload_id", jstr(preview, "upload_id")), target_text),
                   false);
  }
  web::Json result = web::Json::object();
  result["preview_id"] = web::Json::string(preview_id);
  result["upload_id"] = web::Json::string(jstr(pub, "upload_id", jstr(preview, "upload_id")));
  if (target_ptr && target_ptr->is_object()) result["target"] = *target_ptr;
  else result["target"] = web::Json();
  result["job"] = job;
  if (g.json) {
    emit_json(result, std::cout);
  } else {
    std::cout << ctrf("c.progress.published", target_text) << "\n";
    print_job(job, false, std::cout);
  }
  return kOk;
}

int cmd_info(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << info_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (!pa.pos.empty()) return usage_error(g, ctr("c.err.info_args"));
  web::Json info;
  ApiError err;
  if (!api.get("/api/v1/info", &info, &err)) return report_error(g, err);
  if (g.json) emit_json(info, std::cout);
  else print_info(info, std::cout);
  return kOk;
}

int cmd_repos(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << repos_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (!pa.pos.empty()) return usage_error(g, ctr("c.err.repos_args"));
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/repos", &root, &err)) return report_error(g, err);
  if (g.json) emit_json(root, std::cout);
  else print_repos(root, std::cout);
  return kOk;
}

int cmd_packages(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << packages_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.size() < 2 && can_prompt(g)) {
    TargetSpec target;
    int rc = kConfirm;
    if (!choose_target(api, g, &target, false, &rc)) return rc;
    pa.pos = {target.repo, target.codename};
    if (!target.component.empty()) pa.pos.push_back(target.component);
  }
  if (pa.pos.size() < 2 || pa.pos.size() > 3) {
    return usage_error(g, ctr("c.err.packages_args"));
  }
  std::string path = "/api/v1/repos/" + encode_path_segment(pa.pos[0]) + "/" +
                     encode_path_segment(pa.pos[1]);
  if (pa.pos.size() == 3 && !pa.pos[2].empty()) {
    path += "/" + encode_path_segment(pa.pos[2]);
  }
  path += "/packages";
  web::Json packages;
  ApiError err;
  if (!api.get(path, &packages, &err)) return report_error(g, err);
  if (g.json) emit_json(packages, std::cout);
  else print_packages(packages, std::cout);
  return kOk;
}

int cmd_upload(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << upload_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true}});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  TargetSpec target;
  std::string errmsg;
  if (!parse_target(pa, &target, &errmsg)) return usage_error(g, errmsg);
  if (pa.pos.empty() && can_prompt(g)) {
    if (!prompt_file_paths(&pa.pos)) return kConfirm;
  }
  if (pa.pos.empty()) return usage_error(g, ctr("c.err.upload_no_files"));
  if (!target.specified && can_prompt(g)) {
    int rc = kConfirm;
    TargetSpec chosen;
    if (!choose_target(api, g, &chosen, true, &rc)) return rc;
    target = chosen;
  }
  std::vector<UploadFile> files;
  if (!prepare_upload_files(pa.pos, &files, &errmsg)) return usage_error(g, errmsg);

  web::Json upload_id, target_out, job, detail;
  ApiError err;
  if (!do_upload_and_wait(api, g, files, target, &upload_id, &target_out, &job, &detail, &err)) {
    return report_error(g, err);
  }
  if (g.json) {
    web::Json out = web::Json::object();
    out["upload_id"] = upload_id;
    out["target"] = target_out;
    out["job"] = job;
    out["upload"] = detail;
    emit_json(out, std::cout);
  } else {
    print_upload_detail(detail, std::cout);
  }
  return kOk;
}

int cmd_uploads(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << uploads_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (!pa.pos.empty()) return usage_error(g, ctr("c.err.uploads_args"));
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/uploads", &root, &err)) return report_error(g, err);
  if (g.json) emit_json(root, std::cout);
  else print_uploads(root, std::cout);
  return kOk;
}

int cmd_upload_show(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << upload_show_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.empty() && can_prompt(g)) {
    std::string id;
    int rc = kConfirm;
    if (!choose_upload(api, g, &id, &rc)) return rc;
    pa.pos.push_back(id);
  }
  if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.upload_show_id"));
  web::Json detail;
  ApiError err;
  if (!api.get("/api/v1/uploads/" + encode_path_segment(pa.pos[0]), &detail, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(detail, std::cout);
  else print_upload_detail(detail, std::cout);
  return kOk;
}

int cmd_upload_fix(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << upload_fix_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--all", false}});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.empty() && can_prompt(g)) {
    std::string id;
    int rc = kConfirm;
    if (!choose_upload(api, g, &id, &rc)) return rc;
    pa.pos.push_back(id);
  }
  if (pa.pos.empty()) return usage_error(g, ctr("c.err.upload_fix_id"));
  if (pa.pos.size() > 1 && pa.has("--all")) {
    return usage_error(g, ctr("c.err.upload_fix_mix"));
  }
  const std::string upload_id = pa.pos[0];
  std::vector<std::string> ids(pa.pos.begin() + 1, pa.pos.end());

  if (ids.empty()) {
    web::Json detail;
    ApiError err;
    if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), &detail, &err)) {
      return report_error(g, err);
    }
    const bool all = pa.has("--all");
    const web::Json* fixes = detail.find("fixes");
    if (fixes && fixes->is_array()) {
      for (const auto& f : fixes->as_array()) {
        if (all || jbool(f, "selected")) {
          std::string id = jstr(f, "id");
          if (!id.empty()) ids.push_back(id);
        }
      }
    }
  }
  if (ids.empty()) {
    if (g.json) {
      web::Json empty = web::Json::object();
      empty["applied"] = web::Json::array();
      empty["log"] = web::Json::string("");
      emit_json(empty, std::cout);
    } else {
      std::cout << ctr("c.progress.no_fixes") << "\n";
    }
    return kOk;
  }
  web::Json body = web::Json::object();
  web::Json arr = web::Json::array();
  for (const auto& id : ids) arr.push_back(web::Json::string(id));
  body["fix_ids"] = std::move(arr);
  web::Json result;
  ApiError err;
  if (!api.post("/api/v1/uploads/" + encode_path_segment(upload_id) + "/fixes", body, &result,
                &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(result, std::cout);
  else print_upload_fix(result, std::cout);
  return kOk;
}

int cmd_preview(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << preview_help();
    return kOk;
  }
  if (!args.empty() && args[0] == "show") {
    std::vector<std::string> rest(args.begin() + 1, args.end());
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(g, pa.error);
    if (pa.pos.empty() && can_prompt(g)) {
      std::string id;
      int rc = kConfirm;
      if (!choose_preview(api, g, &id, &rc)) return rc;
      pa.pos.push_back(id);
    }
    if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.preview_show_id"));
    web::Json preview;
    ApiError err;
    if (!api.get("/api/v1/previews/" + encode_path_segment(pa.pos[0]), &preview, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(preview, std::cout);
    else print_preview(preview, g.show_unchanged, std::cout);
    return kOk;
  }

  Parsed pa = parse_args(args, {{"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true},
                                {"--sets", true}});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.empty() && can_prompt(g)) {
    std::string id;
    int rc = kConfirm;
    if (!choose_upload(api, g, &id, &rc)) return rc;
    pa.pos.push_back(id);
  }
  if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.preview_id"));
  TargetSpec target;
  std::string errmsg;
  if (!parse_target(pa, &target, &errmsg)) return usage_error(g, errmsg);
  if (!target.specified && can_prompt(g)) {
    int rc = kConfirm;
    TargetSpec chosen;
    if (!choose_target(api, g, &chosen, true, &rc)) return rc;
    target = chosen;
  }
  std::vector<std::size_t> sets;
  bool use_sets = pa.has("--sets");
  if (use_sets && !parse_sets(pa.get("--sets"), &sets, &errmsg)) return usage_error(g, errmsg);

  web::Json preview;
  ApiError err;
  if (!create_preview(api, pa.pos[0], target, sets, use_sets, &preview, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(preview, std::cout);
  else print_preview(preview, g.show_unchanged, std::cout);
  return kOk;
}

int cmd_publish(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << publish_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--upload", true},
                                {"--preview", true},
                                {"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true},
                                {"--sets", true},
                                {"--yes", false},
                                {"--ack", false},
                                {"--dry-run", false},
                                {"--typed", true}});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  bool has_upload = pa.has("--upload");
  bool has_preview = pa.has("--preview");

  if (!has_upload && !has_preview && pa.pos.empty() && can_prompt(g)) {
    std::vector<std::string> modes = {ctr("c.prompt.publish_mode_upload"),
                                      ctr("c.prompt.publish_mode_preview"),
                                      ctr("c.prompt.publish_mode_files"),
                                      ctr("c.prompt.cancel")};
    int sel = -1;
    if (!prompt_choice(g, ctr("c.prompt.publish_mode_title"), modes, &sel)) return kConfirm;
    if (sel == 0) {
      std::string id;
      int rc = kConfirm;
      if (!choose_upload(api, g, &id, &rc)) return rc;
      pa.opts["--upload"].push_back(id);
      has_upload = true;
    } else if (sel == 1) {
      std::string id;
      int rc = kConfirm;
      if (!choose_preview(api, g, &id, &rc)) return rc;
      pa.opts["--preview"].push_back(id);
      has_preview = true;
    } else if (sel == 2) {
      if (!prompt_file_paths(&pa.pos)) return kConfirm;
    } else {
      return kConfirm;
    }
  }

  if (has_upload && has_preview) return usage_error(g, ctr("c.err.publish_mutual"));
  if (has_preview && !pa.pos.empty()) return usage_error(g, ctr("c.err.publish_preview_files"));
  if (has_upload && !pa.pos.empty()) return usage_error(g, ctr("c.err.publish_upload_files"));
  if (!has_upload && !has_preview && pa.pos.empty()) {
    return usage_error(g, ctr("c.err.publish_input"));
  }
  if (has_preview && (pa.has("--target") || pa.has("--repo") || pa.has("--codename") ||
                      pa.has("--component") || pa.has("--sets"))) {
    return usage_error(g, ctr("c.err.publish_target_scope"));
  }
  TargetSpec target;
  std::string errmsg;
  if (!has_preview && !parse_target(pa, &target, &errmsg)) return usage_error(g, errmsg);
  if (!has_preview && !target.specified && can_prompt(g)) {
    int rc = kConfirm;
    TargetSpec chosen;
    if (!choose_target(api, g, &chosen, true, &rc)) return rc;
    target = chosen;
  }
  std::vector<std::size_t> sets;
  bool use_sets = pa.has("--sets");
  if (use_sets && !parse_sets(pa.get("--sets"), &sets, &errmsg)) return usage_error(g, errmsg);

  PublishOptions opts;
  opts.yes = pa.has("--yes");
  opts.ack = pa.has("--ack");
  opts.dry_run = pa.has("--dry-run");
  opts.has_typed = pa.has("--typed");
  opts.typed = pa.get("--typed");

  web::Json preview;
  ApiError err;
  if (has_preview) {
    const std::string preview_id = pa.get("--preview");
    if (preview_id.empty()) return usage_error(g, ctr("c.err.preview_id_empty"));
    if (!api.get("/api/v1/previews/" + encode_path_segment(preview_id), &preview, &err)) {
      return report_error(g, err);
    }
    return run_publish_flow(api, g, preview, opts);
  }

  std::string upload_id;
  if (has_upload) {
    upload_id = pa.get("--upload");
    if (upload_id.empty()) return usage_error(g, ctr("c.err.upload_id_empty"));
  } else {
    std::vector<UploadFile> files;
    if (!prepare_upload_files(pa.pos, &files, &errmsg)) return usage_error(g, errmsg);
    web::Json upload_id_json, target_out, job, detail;
    if (!do_upload_and_wait(api, g, files, target, &upload_id_json, &target_out, &job, &detail,
                            &err)) {
      return report_error(g, err);
    }
    upload_id = jstr(upload_id_json, "upload_id");
  }

  if (!create_preview(api, upload_id, target, sets, use_sets, &preview, &err)) {
    return report_error(g, err);
  }
  return run_publish_flow(api, g, preview, opts);
}

int cmd_job(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << job_help();
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--follow", false}});
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.empty() && can_prompt(g)) {
    std::string id;
    int rc = kConfirm;
    if (!choose_job(api, g, &id, &rc)) return rc;
    pa.pos.push_back(id);
  }
  if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.job_id"));
  const std::string job_id = pa.pos[0];
  web::Json job;
  ApiError err;
  if (pa.has("--follow")) {
    JobWaitOptions wo = wait_options(g);
    if (!wait_job(api, job_id, wo, &job, &err)) return report_error(g, err);
    if (g.json) emit_json(job, std::cout);
    else print_job(job, false, std::cout);
    return kOk;
  }
  if (!api.get("/api/v1/jobs/" + encode_path_segment(job_id), &job, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(job, std::cout);
  else print_job(job, true, std::cout);
  return kOk;
}

int cmd_sync(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << sync_help();
    return kOk;
  }
  if (args.empty() || args[0] == "list") {
    if (args.size() > 1) return usage_error(g, ctr("c.err.sync_list_args"));
    web::Json root;
    ApiError err;
    if (!api.get("/api/v1/sync", &root, &err)) return report_error(g, err);
    if (g.json) emit_json(root, std::cout);
    else print_sync_jobs(root, std::cout);
    return kOk;
  }
  const std::string sub = args[0];
  std::vector<std::string> rest(args.begin() + 1, args.end());
  if (wants_help(rest)) {
    std::cout << sync_help();
    return kOk;
  }
  if (sub == "show") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(g, pa.error);
    if (pa.pos.empty() && can_prompt(g)) {
      std::string name;
      int rc = kConfirm;
      if (!choose_sync(api, g, &name, &rc)) return rc;
      pa.pos.push_back(name);
    }
    if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.sync_show_name"));
    web::Json job;
    ApiError err;
    if (!api.get("/api/v1/sync/" + encode_path_segment(pa.pos[0]), &job, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(job, std::cout);
    else print_sync_job(job, std::cout);
    return kOk;
  }
  if (sub == "packages") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(g, pa.error);
    if (pa.pos.empty() && can_prompt(g)) {
      std::string name;
      int rc = kConfirm;
      if (!choose_sync(api, g, &name, &rc)) return rc;
      pa.pos.push_back(name);
    }
    if (pa.pos.size() < 2 && can_prompt(g)) {
      std::string raw;
      if (!prompt_text(ctr("c.prompt.packages"), "", &raw) || raw.empty()) return kConfirm;
      for (const auto& tok : split_tokens(raw)) pa.pos.push_back(tok);
    }
    if (pa.pos.size() < 2) {
      return usage_error(g, ctr("c.err.sync_packages_name"));
    }
    const std::string name = pa.pos[0];
    web::Json body = web::Json::object();
    web::Json packages = web::Json::array();
    for (std::size_t i = 1; i < pa.pos.size(); ++i) packages.push_back(web::Json::string(pa.pos[i]));
    body["packages"] = std::move(packages);
    web::Json job;
    ApiError err;
    if (!api.post("/api/v1/sync/" + encode_path_segment(name) + "/packages", body, &job, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(job, std::cout);
    else print_sync_job(job, std::cout);
    return kOk;
  }
  if (sub == "run") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(g, pa.error);
    if (pa.pos.empty() && can_prompt(g)) {
      std::string name;
      int rc = kConfirm;
      if (!choose_sync(api, g, &name, &rc)) return rc;
      pa.pos.push_back(name);
    }
    if (pa.pos.size() != 1) return usage_error(g, ctr("c.err.sync_run_name"));
    const std::string name = pa.pos[0];
    web::Json started;
    ApiError err;
    if (!api.post("/api/v1/sync/" + encode_path_segment(name) + "/run", web::Json::object(),
                  &started, &err)) {
      return report_error(g, err);
    }
    const std::string job_id = jstr(started, "job_id");
    const std::string upload_id = jstr(started, "upload_id");
    if (job_id.empty()) {
      ApiError e;
      e.code = "invalid_response";
      e.message = ctr("c.err.invalid_sync_response");
      return report_error(g, e);
    }
    if (!g.json && !g.quiet) std::cerr << ctrf("c.progress.sync_started", name) << "\n";
    web::Json job;
    JobWaitOptions wo = wait_options(g);
    if (!wait_job(api, job_id, wo, &job, &err)) {
      if (g.notify) desktop_notify(ctr("c.notify.sync_failed"), name + ": " + err.message, true);
      return report_error(g, err);
    }
    if (g.notify) {
      desktop_notify(ctr("c.notify.sync_complete"),
                     ctrf("c.progress.sync_upload", name,
                          jstr(started, "upload_id", "?")),
                     false);
    }
    web::Json upload_detail;
    if (!upload_id.empty()) {
      if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), &upload_detail, &err)) {
        return report_error(g, err);
      }
    }
    web::Json target = web::Json();
    if (const web::Json* t = started.find("target")) target = *t;
    if (g.json) {
      web::Json out = web::Json::object();
      out["job_id"] = web::Json::string(job_id);
      out["upload_id"] = web::Json::string(upload_id);
      out["target"] = target;
      out["job"] = job;
      if (!upload_detail.is_null()) out["upload"] = upload_detail;
      emit_json(out, std::cout);
    } else {
      print_job(job, false, std::cout);
      if (!upload_detail.is_null()) {
        std::cout << "\n";
        print_upload_detail(upload_detail, std::cout);
      }
      if (!upload_id.empty()) {
        std::cout << "\n" << ctrf("c.progress.next_publish", upload_id) << "\n";
      }
    }
    return kOk;
  }
  return usage_error(g, ctrf("c.err.sync_unknown", sub));
}

bool resolve_component(const Api& api, const std::string& repo, const std::string& codename,
                       std::string* component, ApiError* err) {
  web::Json root;
  if (!api.get("/api/v1/repos", &root, err)) return false;
  const web::Json* repos = root.find("repos");
  if (repos && repos->is_array()) {
    for (const auto& r : repos->as_array()) {
      if (jstr(r, "name") != repo) continue;
      if (!jstr(r, "error").empty()) {
        err->code = "repo_config_error";
        err->message = jstr(r, "error");
        return false;
      }
      const web::Json* dists = r.find("distributions");
      if (dists && dists->is_array()) {
        for (const auto& d : dists->as_array()) {
          if (jstr(d, "codename") != codename) continue;
          const auto comps = jstrs(d, "components");
          *component = comps.empty() ? "main" : comps.front();
          return true;
        }
      }
      err->code = "target_invalid";
      err->message = ctrf("c.err.distribution_not_found", codename);
      return false;
    }
  }
  err->code = "repo_not_found";
  err->message = ctrf("c.err.repo_not_found", repo);
  return false;
}

bool parse_manage_item(const std::string& raw, ManageItem* item, std::string* err) {
  std::string text = raw;
  item->type = "deb";
  if (text.rfind("deb:", 0) == 0) {
    item->type = "deb";
    text = text.substr(4);
  } else if (text.rfind("src:", 0) == 0) {
    item->type = "source";
    text = text.substr(4);
  } else if (text.rfind("source:", 0) == 0) {
    item->type = "source";
    text = text.substr(7);
  }
  std::size_t eq = text.find('=');
  item->name = text.substr(0, eq == std::string::npos ? std::string::npos : eq);
  item->version = eq == std::string::npos ? "" : text.substr(eq + 1);
  if (item->name.empty()) {
    *err = ctrf("c.err.manage_item", raw);
    return false;
  }
  if (eq != std::string::npos && item->version.empty()) {
    *err = ctrf("c.err.manage_version", raw);
    return false;
  }
  return true;
}

std::string action_label(const std::string& action) {
  if (action == "delete") return ctr("c.manage.delete_action");
  if (action == "clean") return ctr("c.manage.clean_action");
  if (action == "export") return ctr("c.manage.export_action");
  return action;
}

int run_manage(const Api& api, const Global& g, const std::string& action,
               const std::string& repo, const std::string& codename, std::string component,
               const std::vector<ManageItem>& items, const std::string& confirm_arg,
               bool has_confirm) {
  ApiError err;
  if (component.empty()) {
    if (!resolve_component(api, repo, codename, &component, &err)) return report_error(g, err);
  }
  std::string confirm;
  if (action != "export") {
    if (has_confirm) {
      confirm = confirm_arg;
    } else if (!g.non_interactive && ::isatty(STDIN_FILENO)) {
      std::string answer;
      if (!read_line(ctrf("c.confirm.repo_confirm_prompt", codename, action_label(action)),
                     &answer)) {
        ApiError e;
        e.code = "confirmation_required";
        e.message = ctr("c.err.operation_canceled");
        return report_error(g, e);
      }
      confirm = trim_ws(answer);
    }
    if (confirm != codename) {
      ApiError e;
      e.status = 422;
      e.code = "confirmation_required";
      e.message = ctrf("c.err.manage_confirm", codename);
      return report_error(g, e);
    }
  }

  web::Json body = web::Json::object();
  body["action"] = web::Json::string(action);
  if (!confirm.empty()) body["confirm"] = web::Json::string(confirm);
  if (action == "delete") {
    web::Json arr = web::Json::array();
    for (const auto& item : items) {
      web::Json ij = web::Json::object();
      ij["type"] = web::Json::string(item.type);
      ij["name"] = web::Json::string(item.name);
      if (!item.version.empty()) ij["version"] = web::Json::string(item.version);
      arr.push_back(std::move(ij));
    }
    body["items"] = std::move(arr);
  }
  std::string path = "/api/v1/repos/" + encode_path_segment(repo) + "/" +
                     encode_path_segment(codename) + "/" + encode_path_segment(component) +
                     "/manage";
  web::Json started;
  if (!api.post(path, body, &started, &err)) return report_error(g, err);
  const std::string job_id = jstr(started, "job_id");
  if (job_id.empty()) {
    ApiError e;
    e.code = "invalid_response";
    e.message = ctr("c.err.invalid_manage_response");
    return report_error(g, e);
  }
  if (!g.json && !g.quiet) {
    std::cerr << ctrf("c.progress.maintenance_started", action_label(action), repo, codename,
                      component)
              << "\n";
  }
  web::Json job;
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, &job, &err)) {
    if (g.notify) {
      desktop_notify(ctrf("c.notify.repo_failed", action_label(action)),
                     repo + "/" + codename + ": " + err.message, true);
    }
    return report_error(g, err);
  }
  const std::string target = repo + "/" + codename + "/" + component;
  if (g.notify) {
    desktop_notify(ctrf("c.notify.repo_complete", action_label(action)), target, false);
  }
  if (g.json) {
    web::Json out = web::Json::object();
    out["job_id"] = web::Json::string(job_id);
    out["result_url"] = web::Json::string(jstr(started, "result_url"));
    out["action"] = web::Json::string(action);
    out["target"] = web::Json::string(target);
    out["job"] = job;
    emit_json(out, std::cout);
  } else {
    std::cout << ctrf("c.progress.maintenance_done", action_label(action), target) << "\n";
    print_job(job, false, std::cout);
  }
  return kOk;
}

int cmd_repo(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << repo_help();
    return kOk;
  }
  std::vector<std::string> argv = args;
  if (argv.empty() && can_prompt(g)) {
    std::vector<std::string> actions = {
        ctr("c.prompt.repo.export"), ctr("c.prompt.repo.delete"),
        ctr("c.prompt.repo.clean"), ctr("c.prompt.repo.override"),
        ctr("c.prompt.cancel")};
    int sel = -1;
    if (!prompt_choice(g, ctr("c.prompt.repo_title"), actions, &sel)) return kConfirm;
    if (sel == 0) argv = {"export"};
    else if (sel == 1) argv = {"delete"};
    else if (sel == 2) argv = {"clean"};
    else if (sel == 3) argv = {"override"};
    else return kConfirm;
  }
  if (argv.empty()) return usage_error(g, ctr("c.err.repo_need_sub"));
  const std::string sub = argv[0];
  std::vector<std::string> rest(argv.begin() + 1, argv.end());
  if (wants_help(rest)) {
    std::cout << repo_help();
    return kOk;
  }
  if (sub == "override") {
    Parsed pa = parse_args(rest, {{"--yes", false}});
    if (!pa.error.empty()) return usage_error(g, pa.error);
    if (pa.pos.empty() && can_prompt(g)) {
      std::string repo;
      int rc = kConfirm;
      if (!choose_repo(api, g, &repo, &rc)) return rc;
      pa.pos.push_back(repo);
    }
    if (pa.pos.size() < 2 && can_prompt(g)) {
      std::string raw;
      if (!prompt_text(ctr("c.prompt.packages"), "", &raw) || raw.empty()) return kConfirm;
      for (const auto& tok : split_tokens(raw)) pa.pos.push_back(tok);
    }
    if (pa.pos.size() < 2) {
      return usage_error(g, ctr("c.err.repo_override_args"));
    }
    const std::string repo = pa.pos[0];
    std::vector<std::string> packages(pa.pos.begin() + 1, pa.pos.end());
    if (!pa.has("--yes")) {
      if (!g.non_interactive && ::isatty(STDIN_FILENO)) {
        std::string answer;
        if (!read_line(ctrf("c.confirm.repo_override_prompt", repo, packages.size()),
                       &answer) ||
            !is_yes(answer)) {
          if (!g.json) std::cout << ctr("c.progress.canceled") << "\n";
          return kConfirm;
        }
      } else {
        ApiError e;
        e.status = 422;
        e.code = "confirmation_required";
        e.message = ctr("c.err.override_required");
        return report_error(g, e);
      }
    }
    web::Json body = web::Json::object();
    web::Json arr = web::Json::array();
    for (const auto& p : packages) arr.push_back(web::Json::string(p));
    body["packages"] = std::move(arr);
    web::Json result;
    ApiError err;
    if (!api.post("/api/v1/repos/" + encode_path_segment(repo) + "/overrides", body, &result,
                  &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(result, std::cout);
    else print_override_result(result, std::cout);
    return kOk;
  }

  if (sub != "export" && sub != "clean" && sub != "delete") {
    return usage_error(g, ctrf("c.err.repo_unknown", sub));
  }
  std::map<std::string, bool> spec = {{"--component", true}};
  if (sub != "export") spec["--confirm"] = true;
  Parsed pa = parse_args(rest, spec);
  if (!pa.error.empty()) return usage_error(g, pa.error);
  if (pa.pos.size() < 2 && can_prompt(g)) {
    TargetSpec target;
    int rc = kConfirm;
    if (!choose_target(api, g, &target, false, &rc)) return rc;
    pa.pos = {target.repo, target.codename};
    if (!target.component.empty()) pa.opts["--component"] = {target.component};
  }
  if (pa.pos.size() < 2) {
    if (sub == "delete") return usage_error(g, ctr("c.err.repo_delete_args"));
    if (sub == "clean") return usage_error(g, ctr("c.err.repo_clean_args"));
    return usage_error(g, ctr("c.err.repo_export_args"));
  }
  if (sub != "delete" && pa.pos.size() != 2) {
    return usage_error(g, ctrf("c.err.repo_extra_args", sub));
  }
  const std::string repo = pa.pos[0];
  const std::string codename = pa.pos[1];
  const std::string component = pa.get("--component");
  std::vector<ManageItem> items;
  std::string errmsg;
  if (sub == "delete") {
    if (pa.pos.size() < 3 && can_prompt(g)) {
      TargetSpec target;
      target.specified = true;
      target.repo = repo;
      target.codename = codename;
      target.component = component;
      int rc = kConfirm;
      if (!choose_package_items(api, g, target, &items, &rc)) return rc;
      for (const auto& item : items) {
        std::string raw = item.type == "source" ? "src:" : "deb:";
        raw += item.name;
        if (!item.version.empty()) raw += "=" + item.version;
        pa.pos.push_back(raw);
      }
    } else if (pa.pos.size() < 3) {
      return usage_error(g, ctr("c.err.repo_delete_args"));
    }
    for (std::size_t i = 2; i < pa.pos.size(); ++i) {
      ManageItem item;
      if (!parse_manage_item(pa.pos[i], &item, &errmsg)) return usage_error(g, errmsg);
      items.push_back(std::move(item));
    }
  }
  return run_manage(api, g, sub, repo, codename, component, items, pa.get("--confirm"),
                    pa.has("--confirm"));
}

int run_interactive_menu(const Api& api, const Global& g) {
  while (true) {
    std::vector<std::string> actions = {
        ctr("c.menu.upload"),       ctr("c.menu.preview"),
        ctr("c.menu.publish"),      ctr("c.menu.uploads"),
        ctr("c.menu.upload_show"),  ctr("c.menu.upload_fix"),
        ctr("c.menu.packages"),     ctr("c.menu.jobs"),
        ctr("c.menu.sync"),         ctr("c.menu.repo"),
        ctr("c.menu.repos"),        ctr("c.menu.info"),
        ctr("c.menu.quit")};
    int sel = -1;
    if (!prompt_choice(g, ctr("c.menu.title"), actions, &sel)) return kOk;
    int rc = kOk;
    switch (sel) {
      case 0: rc = cmd_upload(api, g, {}); break;
      case 1: rc = cmd_preview(api, g, {}); break;
      case 2: rc = cmd_publish(api, g, {}); break;
      case 3: rc = cmd_uploads(api, g, {}); break;
      case 4: rc = cmd_upload_show(api, g, {}); break;
      case 5: rc = cmd_upload_fix(api, g, {}); break;
      case 6: rc = cmd_packages(api, g, {}); break;
      case 7: rc = cmd_job(api, g, {}); break;
      case 8: {
        std::vector<std::string> sync_actions = {
            ctr("c.prompt.sync.list"), ctr("c.prompt.sync.show"),
            ctr("c.prompt.sync.run"), ctr("c.prompt.sync.packages"),
            ctr("c.prompt.cancel")};
        int ss = -1;
        if (!prompt_choice(g, ctr("c.prompt.sync.title"), sync_actions, &ss)) break;
        if (ss == 0) rc = cmd_sync(api, g, {});
        else if (ss == 1) rc = cmd_sync(api, g, {"show"});
        else if (ss == 2) rc = cmd_sync(api, g, {"run"});
        else if (ss == 3) rc = cmd_sync(api, g, {"packages"});
        break;
      }
      case 9: rc = cmd_repo(api, g, {}); break;
      case 10: rc = cmd_repos(api, g, {}); break;
      case 11: rc = cmd_info(api, g, {}); break;
      default: return kOk;
    }
    if (rc == kUsage) return rc;
    if (rc == kConfirm) std::cerr << ctr("c.err.operation_canceled") << "\n";
  }
}

void print_usage_for(const std::string& command, const std::string& sub) {
  (void)sub;
  if (command == "info") std::cout << info_help();
  else if (command == "repos") std::cout << repos_help();
  else if (command == "packages") std::cout << packages_help();
  else if (command == "upload") std::cout << upload_help();
  else if (command == "uploads") std::cout << uploads_help();
  else if (command == "upload-show") std::cout << upload_show_help();
  else if (command == "upload-fix") std::cout << upload_fix_help();
  else if (command == "preview") std::cout << preview_help();
  else if (command == "publish") std::cout << publish_help();
  else if (command == "job") std::cout << job_help();
  else if (command == "sync") std::cout << sync_help();
  else if (command == "repo") std::cout << repo_help();
  else std::cout << main_usage();
}

}  // namespace
}  // namespace rpp::client

int main(int argc, char** argv) {
  using namespace rpp::client;

  std::vector<std::string> raw;
  for (int i = 1; i < argc; ++i) raw.emplace_back(argv[i]);
  std::vector<std::string> remaining;
  Global g = prescan(raw, &remaining);

  // Script mode is explicitly machine-oriented: JSON output, no prompts and
  // exit immediately on the first failure.
  if (g.non_interactive) g.json = true;

  rpp::Lang lang = rpp::detect_lang();
  bool lang_ok = true;
  if (!g.lang.empty()) {
    lang = rpp::parse_lang(g.lang, &lang_ok);
    if (!lang_ok) lang = rpp::detect_lang();
  }
  rpp::set_lang(lang);
  if (!g.lang.empty() && !lang_ok) {
    std::string msg = ctrf("c.err.bad_lang", g.lang);
    if (g.json) {
      ApiError e;
      e.code = "usage_error";
      e.message = msg;
      emit_error_json(e, std::cerr);
    } else {
      std::cerr << msg << "\n";
    }
    return kUsage;
  }

  if (!g.error.empty()) {
    if (g.json) {
      ApiError e;
      e.code = "usage_error";
      e.message = g.error;
      emit_error_json(e, std::cerr);
    } else {
      std::cerr << ctrf("c.err.usage", g.error) << "\n";
    }
    return kUsage;
  }
  if (g.version) {
    if (g.json) {
      rpp::web::Json v = rpp::web::Json::object();
      v["name"] = rpp::web::Json::string("rpp-client");
      v["version"] = rpp::web::Json::string(RPP_VERSION);
      emit_json(v, std::cout);
    } else {
      std::cout << "rpp-client " RPP_VERSION << "\n";
    }
    return kOk;
  }
  if (!remaining.empty() && (remaining[0] == "-h" || remaining[0] == "--help")) {
    std::cout << main_usage();
    return kOk;
  }
  if (!remaining.empty() && remaining[0] == "help") {
    if (remaining.size() == 1) std::cout << main_usage();
    else print_usage_for(remaining[1], remaining.size() > 2 ? remaining[2] : "");
    return kOk;
  }
  if (remaining.empty() && !can_prompt(g)) {
    if (g.json) {
      ApiError e;
      e.code = "usage_error";
      e.message = ctr("c.err.no_command");
      emit_error_json(e, std::cerr);
    } else {
      std::cerr << main_usage();
    }
    return kUsage;
  }

  ClientConfig cfg;
  if (!load_client_config(g.config_path, &cfg)) {
    if (g.json) {
      ApiError e;
      e.code = "config_error";
      e.message = cfg.error;
      emit_error_json(e, std::cerr);
    } else {
      std::cerr << ctrf("c.err.api", cfg.error) << "\n";
    }
    return kConfig;
  }
  if (g.lang.empty() && !cfg.language.empty() && cfg.language != "auto") {
    bool ok = false;
    rpp::Lang configured = rpp::parse_lang(cfg.language, &ok);
    if (ok) rpp::set_lang(configured);
  }
  if (g.server.empty()) {
    if (const char* env = std::getenv("RPP_SERVER"); env && *env) g.server = env;
    else if (const char* env2 = std::getenv("RPP_RELEASE_SERVER"); env2 && *env2) g.server = env2;
    else g.server = cfg.server;
  }
  if (!g.show_unchanged_set) g.show_unchanged = cfg.show_unchanged;
  g.notify = g.no_notify ? false : cfg.notify;

  Endpoint ep;
  std::string ep_err;
  if (!parse_endpoint(g.server, &ep, &ep_err)) {
    std::string msg = ctrf("c.err.server_address", g.server, ep_err);
    if (g.json) {
      ApiError e;
      e.code = "config_error";
      e.message = msg;
      emit_error_json(e, std::cerr);
    } else {
      std::cerr << ctrf("c.err.api", msg) << "\n";
    }
    return kConfig;
  }
  Api api(ep);

  if (remaining.empty()) return run_interactive_menu(api, g);
  std::vector<std::string> args(remaining.begin() + 1, remaining.end());
  const std::string command = remaining[0];
  if (command == "menu") return run_interactive_menu(api, g);
  if (command == "info") return cmd_info(api, g, args);
  if (command == "repos") return cmd_repos(api, g, args);
  if (command == "packages") return cmd_packages(api, g, args);
  if (command == "upload") return cmd_upload(api, g, args);
  if (command == "uploads") return cmd_uploads(api, g, args);
  if (command == "upload-show") return cmd_upload_show(api, g, args);
  if (command == "upload-fix") return cmd_upload_fix(api, g, args);
  if (command == "preview") return cmd_preview(api, g, args);
  if (command == "publish") return cmd_publish(api, g, args);
  if (command == "job") return cmd_job(api, g, args);
  if (command == "sync") return cmd_sync(api, g, args);
  if (command == "repo") return cmd_repo(api, g, args);
  std::string msg = ctrf("c.err.unknown_command", command);
  if (g.json) {
    ApiError e;
    e.code = "usage_error";
    e.message = msg;
    emit_error_json(e, std::cerr);
  } else {
    std::cerr << ctrf("c.err.api", msg) << "\n";
    std::cerr << ctr("c.err.run_help") << "\n";
  }
  return kUsage;
}
