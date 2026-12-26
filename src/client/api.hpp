#pragma once

#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

#include "client/http.hpp"
#include "web/json.hpp"

namespace rpp::client {

struct ApiError {
  bool transport = false;
  int status = 0;
  std::string code;
  std::string message;
};

struct UploadFile {
  std::string path;
  std::string filename;
  std::uint64_t size = 0;
};

// Client for /api/v1.  Every method returns false and fills ApiError on either
// a transport failure or a JSON error envelope from the server.
class Api {
 public:
  explicit Api(Endpoint endpoint) : ep_(std::move(endpoint)) {}

  const Endpoint& endpoint() const { return ep_; }

  bool get(const std::string& path, web::Json* out, ApiError* err) const;
  bool post(const std::string& path, const web::Json& body, web::Json* out,
            ApiError* err) const;
  bool post_multipart(
      const std::string& path,
      const std::vector<std::pair<std::string, std::string>>& fields,
      const std::vector<UploadFile>& files, web::Json* out, ApiError* err,
      const std::function<void(std::uint64_t, std::uint64_t)>& progress = {}) const;

 private:
  bool send(const std::string& method, const std::string& path,
            const std::vector<std::pair<std::string, std::string>>& headers,
            std::string_view body, HttpResponse* resp, ApiError* err) const;

  Endpoint ep_;
};

struct JobWaitOptions {
  bool quiet = false;
  bool progress_on_tty = true;
  bool stream_log = true;
  std::ostream* log = nullptr;  // defaults to std::cerr
  int poll_ms = 150;
  int timeout_seconds = 3600;  // 0 disables the overall wait deadline
};

// Polls GET /api/v1/jobs/{id} until it is done or failed.  While waiting it
// streams new job log text and (on a terminal) a one-line progress indicator.
bool wait_job(const Api& api, const std::string& job_id, const JobWaitOptions& opts,
              web::Json* out, ApiError* err);

// Parses the standard {"error":{...}} envelope.  Useful when handling API
// responses directly.
bool parse_api_error(int status, const std::string& reason, const std::string& body,
                     ApiError* err);

}  // namespace rpp::client
