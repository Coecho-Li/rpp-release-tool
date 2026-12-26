#include "client/api.hpp"

#include "client/json_util.hpp"
#include "client/messages.hpp"
#include "i18n.hpp"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <thread>

namespace rpp::client {
namespace {

std::string prefix_path(const Endpoint& ep, const std::string& path) {
  if (ep.base_path.empty()) return path;
  return ep.base_path + path;
}

std::string with_lang(const std::string& path) {
  std::string out = path;
  out += out.find('?') == std::string::npos ? '?' : '&';
  out += "lang=" + lang_code(current_lang());
  return out;
}

std::string reason_for(int status) {
  switch (status) {
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    case 500: return "Internal Server Error";
    default: return "HTTP " + std::to_string(status);
  }
}

std::string hex_token() {
  std::random_device rd;
  std::uint64_t a = (static_cast<std::uint64_t>(rd()) << 32) ^ rd();
  std::uint64_t b = (static_cast<std::uint64_t>(::getpid()) << 32) ^
                    static_cast<std::uint64_t>(
                        std::chrono::steady_clock::now().time_since_epoch().count());
  char buf[40];
  std::snprintf(buf, sizeof(buf), "%016llx%016llx",
                static_cast<unsigned long long>(a), static_cast<unsigned long long>(b));
  return buf;
}

std::string quote_header_value(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(c);
    } else if (c == '\r' || c == '\n') {
      out.push_back(' ');
    } else {
      out.push_back(c);
    }
  }
  return out;
}

bool write_bytes(int fd, const char* data, std::size_t size, std::string* err) {
  return write_all(fd, data, size, err);
}

bool map_error_response(int status, const std::string& reason, const std::string& body,
                        ApiError* err) {
  parse_api_error(status, reason, body, err);
  return false;
}

}  // namespace

bool parse_api_error(int status, const std::string& reason, const std::string& body,
                     ApiError* err) {
  ApiError e;
  e.status = status;
  web::Json parsed;
  if (web::Json::parse(body, &parsed) && parsed.is_object()) {
    const web::Json* ev = parsed.find("error");
    if (ev && ev->is_object()) {
      e.code = jstr(*ev, "code");
      e.message = jstr(*ev, "message");
      if (e.code.empty()) e.code = "http_error";
      if (e.message.empty()) e.message = reason_for(status);
      if (err) *err = e;
      return true;
    }
  }
  e.code = "http_error";
  e.message = reason.empty() ? reason_for(status) : reason;
  if (body.size() < 512 && !body.empty()) {
    std::string text = body;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    if (!text.empty()) e.message += ": " + text;
  }
  if (err) *err = e;
  return true;
}

bool Api::send(const std::string& method, const std::string& path,
               const std::vector<std::pair<std::string, std::string>>& headers,
               std::string_view body, HttpResponse* resp, ApiError* err) const {
  HttpResponse r;
  std::string http_err;
  if (!http_request(ep_, method, prefix_path(ep_, with_lang(path)), headers, body, &r,
                    &http_err)) {
    if (err) {
      ApiError e;
      e.transport = true;
      e.code = "network_error";
      e.message = http_err.empty() ? ctr("c.http.network") : http_err;
      *err = std::move(e);
    }
    return false;
  }
  if (r.status < 200 || r.status >= 300) {
    map_error_response(r.status, r.reason, r.body, err);
    return false;
  }
  if (resp) *resp = std::move(r);
  return true;
}

bool Api::get(const std::string& path, web::Json* out, ApiError* err) const {
  HttpResponse resp;
  if (!send("GET", path, {}, {}, &resp, err)) return false;
  web::Json parsed;
  std::string perr;
  if (resp.body.empty()) {
    if (out) *out = web::Json::object();
    return true;
  }
  if (!web::Json::parse(resp.body, &parsed, &perr)) {
    if (err) {
      ApiError e;
      e.status = resp.status;
      e.code = "invalid_response";
      e.message = ctrf("c.http.bad_json", perr);
      *err = std::move(e);
    }
    return false;
  }
  if (out) *out = std::move(parsed);
  return true;
}

bool Api::post(const std::string& path, const web::Json& body, web::Json* out,
               ApiError* err) const {
  std::string payload = body.dump();
  std::vector<std::pair<std::string, std::string>> headers = {
      {"Content-Type", "application/json"},
  };
  HttpResponse resp;
  if (!send("POST", path, headers, payload, &resp, err)) return false;
  web::Json parsed;
  std::string perr;
  if (resp.body.empty()) {
    if (out) *out = web::Json::object();
    return true;
  }
  if (!web::Json::parse(resp.body, &parsed, &perr)) {
    if (err) {
      ApiError e;
      e.status = resp.status;
      e.code = "invalid_response";
      e.message = ctrf("c.http.bad_json", perr);
      *err = std::move(e);
    }
    return false;
  }
  if (out) *out = std::move(parsed);
  return true;
}

bool Api::post_multipart(
    const std::string& path,
    const std::vector<std::pair<std::string, std::string>>& fields,
    const std::vector<UploadFile>& files, web::Json* out, ApiError* err,
    const std::function<void(std::uint64_t, std::uint64_t)>& progress) const {
  if (files.empty()) {
    if (err) {
      ApiError e;
      e.code = "no_files";
      e.message = ctr("c.http.no_files");
      *err = std::move(e);
    }
    return false;
  }

  const std::string boundary = "----rpp-client-" + hex_token();
  std::string field_prefix;
  for (const auto& [name, value] : fields) {
    field_prefix += "--" + boundary + "\r\n";
    field_prefix += "Content-Disposition: form-data; name=\"" +
                    quote_header_value(name) + "\"\r\n\r\n";
    field_prefix += value + "\r\n";
  }

  std::uint64_t total = static_cast<std::uint64_t>(field_prefix.size());
  std::vector<std::string> heads;
  heads.reserve(files.size());
  for (const auto& f : files) {
    std::string head = "--" + boundary + "\r\n";
    head += "Content-Disposition: form-data; name=\"files\"; filename=\"" +
            quote_header_value(f.filename) + "\"\r\n";
    head += "Content-Type: application/octet-stream\r\n\r\n";
    total += static_cast<std::uint64_t>(head.size()) + f.size + 2;
    heads.push_back(std::move(head));
  }
  const std::string closing = "--" + boundary + "--\r\n";
  total += static_cast<std::uint64_t>(closing.size());

  const std::string content_type = "multipart/form-data; boundary=" + boundary;
  std::uint64_t sent = 0;
  auto writer = [&](int fd, std::string* werr) -> bool {
    if (!write_bytes(fd, field_prefix.data(), field_prefix.size(), werr)) return false;
    sent += field_prefix.size();
    if (progress) progress(sent, total);
    for (std::size_t i = 0; i < files.size(); ++i) {
      if (!write_bytes(fd, heads[i].data(), heads[i].size(), werr)) return false;
      sent += heads[i].size();
      std::ifstream in(files[i].path, std::ios::binary);
      if (!in) {
        if (werr) *werr = ctrf("c.http.open_failed", files[i].path);
        return false;
      }
      char buf[64 * 1024];
      std::uint64_t file_sent = 0;
      while (in) {
        in.read(buf, sizeof(buf));
        std::streamsize n = in.gcount();
        if (n <= 0) break;
        if (!write_bytes(fd, buf, static_cast<std::size_t>(n), werr)) return false;
        sent += static_cast<std::uint64_t>(n);
        file_sent += static_cast<std::uint64_t>(n);
        if (progress && (file_sent % (256 * 1024) < static_cast<std::uint64_t>(n) ||
                         i + 1 == files.size() && file_sent == files[i].size)) {
          progress(sent, total);
        }
      }
      if (!write_bytes(fd, "\r\n", 2, werr)) return false;
      sent += 2;
    }
    if (!write_bytes(fd, closing.data(), closing.size(), werr)) return false;
    sent += closing.size();
    if (progress) progress(sent, total);
    return true;
  };

  HttpResponse resp;
  std::string http_err;
  if (!http_request_stream(ep_, "POST", prefix_path(ep_, with_lang(path)),
                           {{"Content-Type", content_type}}, total, writer, &resp,
                           &http_err)) {
    if (err) {
      ApiError e;
      e.transport = true;
      e.code = "network_error";
      e.message = http_err.empty() ? ctr("c.http.network") : http_err;
      *err = std::move(e);
    }
    return false;
  }
  if (resp.status < 200 || resp.status >= 300) {
    return map_error_response(resp.status, resp.reason, resp.body, err);
  }
  web::Json parsed;
  std::string perr;
  if (resp.body.empty()) {
    if (out) *out = web::Json::object();
    return true;
  }
  if (!web::Json::parse(resp.body, &parsed, &perr)) {
    if (err) {
      ApiError e;
      e.status = resp.status;
      e.code = "invalid_response";
      e.message = ctrf("c.http.bad_json", perr);
      *err = std::move(e);
    }
    return false;
  }
  if (out) *out = std::move(parsed);
  return true;
}

bool wait_job(const Api& api, const std::string& job_id, const JobWaitOptions& opts,
              web::Json* out, ApiError* err) {
  std::ostream* log = opts.log ? opts.log : &std::cerr;
  const bool tty = opts.progress_on_tty && ::isatty(STDERR_FILENO);
  std::string last_log;
  std::uint64_t last_bytes = 0;
  std::string progress_text;
  std::string path = "/api/v1/jobs/" + url_encode(job_id);
  const bool has_deadline = opts.timeout_seconds > 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(std::max(1, opts.timeout_seconds));

  auto clear_progress = [&]() {
    if (!progress_text.empty()) {
      *log << "\r\033[K";
      log->flush();
      progress_text.clear();
    }
  };

  auto show_progress = [&](const web::Json& job) {
    if (!tty || opts.quiet) return;
    std::string text = "[" + jstr(job, "kind", "job") + "] " + jstr(job, "state", "?");
    if (job.contains("progress")) {
      text += " " + std::to_string(jint(job, "progress")) + "%";
    }
    if (text != progress_text) {
      progress_text = text;
      *log << "\r\033[K" << progress_text;
      log->flush();
    }
  };

  while (true) {
    if (has_deadline && std::chrono::steady_clock::now() >= deadline) {
      clear_progress();
      if (err) {
        ApiError e;
        e.code = "job_timeout";
        e.message = ctrf("c.http.job_timeout", job_id);
        *err = std::move(e);
      }
      return false;
    }
    web::Json job;
    if (!api.get(path, &job, err)) return false;
    std::string state = jstr(job, "state");

    if (!opts.quiet) {
      std::string current_log = jstr(job, "log");
      std::uint64_t total = current_log.size();
      const web::Json* lb = job.find("log_bytes");
      const bool have_bytes = lb && lb->is_number();
      if (have_bytes) {
        const std::int64_t v = lb->as_int();
        if (v >= 0) total = static_cast<std::uint64_t>(v);
      }
      const bool truncated =
          have_bytes && jbool(job, "log_truncated", current_log.compare(0, 4, "…\n") == 0);
      if (opts.stream_log && (current_log != last_log || total != last_bytes)) {
        std::string chunk;
        if (truncated) {
          const std::string kPrefix = "…\n";
          const bool has_prefix = current_log.compare(0, kPrefix.size(), kPrefix) == 0;
          const std::string tail = has_prefix ? current_log.substr(kPrefix.size()) : current_log;
          const std::uint64_t tail_len = tail.size();
          if (last_log.empty() && last_bytes == 0) {
            chunk = current_log;
          } else if (last_bytes > total) {
            chunk = current_log;
          } else {
            const std::uint64_t window_start = total > tail_len ? total - tail_len : 0;
            if (last_bytes <= window_start) {
              chunk = has_prefix ? current_log : (kPrefix + tail);
            } else {
              const std::uint64_t off = last_bytes - window_start;
              if (off < tail_len) chunk = tail.substr(static_cast<std::size_t>(off));
            }
          }
        } else if (last_log.empty()) {
          chunk = current_log;
        } else if (current_log.size() > last_log.size() &&
                   current_log.compare(0, last_log.size(), last_log) == 0) {
          chunk = current_log.substr(last_log.size());
        } else if (current_log != last_log) {
          chunk = current_log;
        }
        if (!chunk.empty()) {
          clear_progress();
          *log << chunk;
          if (chunk.back() != '\n') *log << "\n";
          log->flush();
        }
        last_log = std::move(current_log);
        last_bytes = total;
      }
      show_progress(job);
    }

    if (state == "done") {
      clear_progress();
      if (out) *out = std::move(job);
      return true;
    }
    if (state == "failed") {
      clear_progress();
      std::string msg = jstr(job, "error");
      if (msg.empty()) msg = ctrf("c.http.job_failed", job_id);
      if (err) {
        ApiError e;
        e.code = "job_failed";
        e.message = msg;
        *err = std::move(e);
      }
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(std::max(20, opts.poll_ms)));
  }
}

}  // namespace rpp::client
