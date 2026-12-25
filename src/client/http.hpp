#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rpp::client {

struct Endpoint {
  bool unix_socket = false;
  std::string socket_path;
  std::string host;
  std::string port;
  std::string base_path;  // optional reverse-proxy prefix, no trailing slash
};

// Parses "http://host:port[/prefix]" or "unix:/path/to/socket".  HTTPS is not
// implemented because the client is meant to talk to a loopback/TCP or Unix
// socket --web process (put an authenticated reverse proxy in front if needed).
bool parse_endpoint(const std::string& raw, Endpoint* out, std::string* err);

struct HttpResponse {
  int status = 0;
  std::string reason;
  std::map<std::string, std::string> headers;
  std::string body;
};

// Sends a request and reads one response.  The body writer receives the
// connected socket and must write exactly `content_length` bytes.
using BodyWriter = std::function<bool(int fd, std::string* err)>;

bool write_all(int fd, const char* data, std::size_t size, std::string* err);

bool http_request(const Endpoint& ep, const std::string& method, const std::string& path,
                  const std::vector<std::pair<std::string, std::string>>& headers,
                  std::string_view body, HttpResponse* out, std::string* err);

bool http_request_stream(const Endpoint& ep, const std::string& method, const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         std::uint64_t content_length, const BodyWriter& writer,
                         HttpResponse* out, std::string* err);

std::string url_encode(std::string_view s);

}  // namespace rpp::client
