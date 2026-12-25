#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

namespace rpp::web {
namespace {

char hex_digit(unsigned v) { return "0123456789abcdef"[v & 0xf]; }

bool is_unreserved(unsigned char c) {
  return std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~';
}

}  // namespace

std::string random_id(std::size_t bytes) {
  std::vector<unsigned char> buf(bytes);
  std::random_device rd;
  for (auto& b : buf) b = static_cast<unsigned char>(rd());
  std::string out;
  out.reserve(bytes * 2);
  for (unsigned char b : buf) {
    out.push_back(hex_digit(b >> 4));
    out.push_back(hex_digit(b));
  }
  return out;
}

std::string html_escape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

std::string json_escape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 16);
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[7];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  return out;
}

std::string url_encode(std::string_view s) {
  std::string out;
  for (unsigned char c : s) {
    if (is_unreserved(c)) {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(hex_digit(c >> 4));
      out.push_back(hex_digit(c));
    }
  }
  return out;
}

std::string url_decode(std::string_view s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '+') {
      out.push_back(' ');
    } else if (s[i] == '%' && i + 2 < s.size()) {
      auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      int a = hex(s[i + 1]);
      int b = hex(s[i + 2]);
      if (a >= 0 && b >= 0) {
        out.push_back(static_cast<char>((a << 4) | b));
        i += 2;
      } else {
        out.push_back(s[i]);
      }
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

std::vector<std::pair<std::string, std::string>> parse_pairs(std::string_view s) {
  std::vector<std::pair<std::string, std::string>> out;
  std::size_t pos = 0;
  while (pos <= s.size()) {
    std::size_t amp = s.find('&', pos);
    std::string_view pair = s.substr(pos, amp == std::string_view::npos ? s.size() - pos : amp - pos);
    auto eq = pair.find('=');
    std::string key = url_decode(eq == std::string_view::npos ? pair : pair.substr(0, eq));
    std::string val = eq == std::string_view::npos ? "" : url_decode(pair.substr(eq + 1));
    if (!key.empty()) out.emplace_back(std::move(key), std::move(val));
    if (amp == std::string_view::npos) break;
    pos = amp + 1;
  }
  return out;
}

std::map<std::string, std::string> parse_query(std::string_view s) {
  std::map<std::string, std::string> out;
  for (auto& [key, val] : parse_pairs(s)) out[key] = std::move(val);
  return out;
}

std::map<std::string, std::string> parse_form(std::string_view s) { return parse_query(s); }

std::string format_time(std::time_t t) {
  std::tm tm{};
  localtime_r(&t, &tm);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
  return buf;
}

std::string human_bytes(std::uint64_t n) {
  static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double v = static_cast<double>(n);
  int u = 0;
  while (v >= 1024.0 && u < 4) {
    v /= 1024.0;
    ++u;
  }
  char buf[32];
  if (u == 0) std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(n));
  else std::snprintf(buf, sizeof(buf), "%.1f %s", v, units[u]);
  return buf;
}

bool starts_with(std::string_view s, std::string_view prefix) {
  return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

std::string sanitize_filename(std::string_view name) {
  std::size_t slash = name.find_last_of("/\\");
  if (slash != std::string_view::npos) name = name.substr(slash + 1);
  std::string out;
  for (unsigned char c : name) {
    if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':' || c == '*' ||
        c == '"' || c == '?') {
      out.push_back('_');
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
  if (out.empty()) out = "upload";
  if (out.size() > 180) out.resize(180);
  return out;
}

std::vector<std::string> split_lines(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream is(s);
  std::string line;
  while (std::getline(is, line)) out.push_back(line);
  return out;
}

// ---- Job ------------------------------------------------------------------

void Job::set_state(std::string s) {
  std::lock_guard<std::mutex> lg(mu_);
  state = std::move(s);
}
void Job::set_progress(int p) {
  std::lock_guard<std::mutex> lg(mu_);
  progress = std::clamp(p, 0, 100);
}
void Job::set_result_url(std::string url) {
  std::lock_guard<std::mutex> lg(mu_);
  result_url = std::move(url);
}
void Job::append_log(std::string_view text) {
  std::lock_guard<std::mutex> lg(mu_);
  if (log.size() < 2 * 1024 * 1024) log.append(text);
}
void Job::finish(std::string result, std::string err) {
  std::lock_guard<std::mutex> lg(mu_);
  result_url = std::move(result);
  error = std::move(err);
  if (!error.empty()) state = "failed";
  else state = "done";
  progress = 100;
}
std::string Job::snapshot_state() const {
  std::lock_guard<std::mutex> lg(mu_);
  return state;
}
std::string Job::snapshot_log() const {
  std::lock_guard<std::mutex> lg(mu_);
  return log;
}
std::string Job::snapshot_error() const {
  std::lock_guard<std::mutex> lg(mu_);
  return error;
}
std::string Job::snapshot_result() const {
  std::lock_guard<std::mutex> lg(mu_);
  return result_url;
}
int Job::snapshot_progress() const {
  std::lock_guard<std::mutex> lg(mu_);
  return progress;
}

std::string JobManager::start(std::string kind, std::function<void(Job&)> fn) {
  auto job = std::make_shared<Job>();
  job->id = random_id(8);
  job->kind = std::move(kind);
  job->created = std::time(nullptr);

  {
    std::lock_guard<std::mutex> lg(mu_);
    // Drop very old finished jobs; in-flight ones stay.
    for (auto it = jobs_.begin(); it != jobs_.end();) {
      if (it->second->snapshot_state() == "done" || it->second->snapshot_state() == "failed") {
        if (std::time(nullptr) - it->second->created > 24 * 3600) it = jobs_.erase(it);
        else ++it;
      } else {
        ++it;
      }
    }
    jobs_[job->id] = job;
  }

  std::thread([job, fn = std::move(fn)]() mutable {
    job->set_state("running");
    job->set_progress(1);
    try {
      fn(*job);
    } catch (const std::exception& e) {
      job->append_log(std::string("\njob failed: ") + e.what() + "\n");
      job->finish({}, e.what());
    } catch (...) {
      job->append_log("\njob failed: unknown exception\n");
      job->finish({}, "unknown exception");
    }
    std::string state = job->snapshot_state();
    if (state == "running" || state == "queued") job->finish(job->snapshot_result());
  }).detach();
  return job->id;
}

std::shared_ptr<Job> JobManager::get(const std::string& id) const {
  std::lock_guard<std::mutex> lg(mu_);
  auto it = jobs_.find(id);
  return it == jobs_.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<Job>> JobManager::list() const {
  std::lock_guard<std::mutex> lg(mu_);
  std::vector<std::shared_ptr<Job>> out;
  out.reserve(jobs_.size());
  for (const auto& [id, job] : jobs_) {
    (void)id;
    out.push_back(job);
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    if (a->created != b->created) return a->created > b->created;
    return a->id > b->id;
  });
  return out;
}

bool JobManager::wait_all(int timeout_seconds) const {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(std::max(0, timeout_seconds));
  while (true) {
    bool busy = false;
    {
      std::lock_guard<std::mutex> lg(mu_);
      for (const auto& [id, job] : jobs_) {
        (void)id;
        std::string state = job->snapshot_state();
        if (state != "done" && state != "failed") {
          busy = true;
          break;
        }
      }
    }
    if (!busy) return true;
    if (std::chrono::steady_clock::now() >= deadline) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

bool JobManager::running_for(const std::string& result_prefix) const {
  std::lock_guard<std::mutex> lg(mu_);
  for (const auto& [id, job] : jobs_) {
    (void)id;
    std::string state = job->snapshot_state();
    if (state == "done" || state == "failed") continue;
    if (starts_with(job->snapshot_result(), result_prefix)) return true;
  }
  return false;
}

}  // namespace rpp::web
