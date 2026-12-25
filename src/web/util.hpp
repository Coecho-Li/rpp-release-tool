#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace rpp::web {

namespace fs = std::filesystem;

std::string random_id(std::size_t bytes = 12);
std::string html_escape(std::string_view s);
std::string json_escape(std::string_view s);
std::string url_encode(std::string_view s);
std::string url_decode(std::string_view s);
std::map<std::string, std::string> parse_query(std::string_view s);
std::map<std::string, std::string> parse_form(std::string_view s);
std::vector<std::pair<std::string, std::string>> parse_pairs(std::string_view s);
std::string format_time(std::time_t t);
std::string human_bytes(std::uint64_t n);
bool starts_with(std::string_view s, std::string_view prefix);
std::string sanitize_filename(std::string_view name);
std::vector<std::string> split_lines(const std::string& s);

struct Job {
  std::string id;
  std::string kind;
  std::string state = "queued";  // queued | running | done | failed
  std::string log;
  std::string error;
  std::string result_url;
  int progress = 0;
  std::time_t created = 0;

  void set_state(std::string s);
  void set_progress(int p);
  // Advertise the result early so maintenance jobs can see that this job still
  // needs its input (e.g. an upload directory) and must not delete it.
  void set_result_url(std::string url);
  void append_log(std::string_view text);
  void finish(std::string result, std::string err = {});
  std::string snapshot_state() const;
  std::string snapshot_log() const;
  std::string snapshot_error() const;
  std::string snapshot_result() const;
  int snapshot_progress() const;

 private:
  mutable std::mutex mu_;
};

class JobManager {
 public:
  std::string start(std::string kind, std::function<void(Job&)> fn);
  std::shared_ptr<Job> get(const std::string& id) const;
  std::vector<std::shared_ptr<Job>> list() const;
  bool running_for(const std::string& result_prefix) const;
  // Give in-flight jobs a chance to finish during shutdown.  Returns true when
  // every job reached a terminal state before the timeout.
  bool wait_all(int timeout_seconds) const;

 private:
  mutable std::mutex mu_;
  std::map<std::string, std::shared_ptr<Job>> jobs_;
};

}  // namespace rpp::web
