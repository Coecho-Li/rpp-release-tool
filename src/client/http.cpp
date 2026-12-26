#include "client/http.hpp"

#include "client/messages.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace rpp::client {
namespace {

constexpr int kConnectTimeoutMs = 10000;
constexpr int kIoTimeoutSeconds = 60;
constexpr std::size_t kMaxResponseBytes = 64 * 1024 * 1024;

bool starts_with(std::string_view s, std::string_view p) {
  return s.size() >= p.size() && s.substr(0, p.size()) == p;
}

bool set_nonblocking(int fd, bool on) {
  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0) return false;
  int next = on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
  return ::fcntl(fd, F_SETFL, next) == 0;
}

bool connect_with_timeout(int fd, const sockaddr* addr, socklen_t len) {
  if (!set_nonblocking(fd, true)) return ::connect(fd, addr, len) == 0;
  int rc = ::connect(fd, addr, len);
  if (rc != 0 && errno != EINPROGRESS) {
    set_nonblocking(fd, false);
    return false;
  }
  if (rc != 0) {
    pollfd pfd{fd, POLLOUT, 0};
    int pr = 0;
    do {
      pr = ::poll(&pfd, 1, kConnectTimeoutMs);
    } while (pr < 0 && errno == EINTR);
    if (pr <= 0) {
      if (pr == 0) errno = ETIMEDOUT;
      set_nonblocking(fd, false);
      return false;
    }
    int so_error = 0;
    socklen_t so_len = sizeof(so_error);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &so_len) != 0) {
      set_nonblocking(fd, false);
      return false;
    }
    if (so_error != 0) {
      errno = so_error;
      set_nonblocking(fd, false);
      return false;
    }
  }
  set_nonblocking(fd, false);
  return true;
}

void configure_io_timeouts(int fd) {
  timeval tv{};
  tv.tv_sec = kIoTimeoutSeconds;
  tv.tv_usec = 0;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

std::string trim(std::string s) {
  std::size_t b = 0;
  while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
  std::size_t e = s.size();
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
  return s.substr(b, e - b);
}

std::string lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

std::string host_header(const Endpoint& ep) {
  if (ep.unix_socket) return "localhost";
  std::string h = ep.host;
  if (h.find(':') != std::string::npos) h = "[" + h + "]";
  if (!ep.port.empty() && ep.port != "80") h += ":" + ep.port;
  return h;
}

int connect_endpoint(const Endpoint& ep, std::string* err) {
  if (ep.unix_socket) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
      if (err) *err = std::string("socket: ") + std::strerror(errno);
      return -1;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (ep.socket_path.size() >= sizeof(addr.sun_path)) {
      if (err) *err = ctr("c.http.socket_too_long");
      ::close(fd);
      return -1;
    }
    std::strncpy(addr.sun_path, ep.socket_path.c_str(), sizeof(addr.sun_path) - 1);
    if (!connect_with_timeout(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr))) {
      if (err) *err = ctrf("c.http.connect_failed", ep.socket_path) + ": " + std::strerror(errno);
      ::close(fd);
      return -1;
    }
    configure_io_timeouts(fd);
    return fd;
  }

  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  addrinfo* res = nullptr;
  int rc = ::getaddrinfo(ep.host.c_str(), ep.port.c_str(), &hints, &res);
  if (rc != 0) {
    if (err) *err = ctrf("c.http.resolve_failed", ep.host, gai_strerror(rc));
    return -1;
  }
  int fd = -1;
  std::string last_error = ctr("c.http.network");
  for (addrinfo* ai = res; ai; ai = ai->ai_next) {
    fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) {
      last_error = std::string("socket: ") + std::strerror(errno);
      continue;
    }
    if (connect_with_timeout(fd, ai->ai_addr, ai->ai_addrlen)) {
      configure_io_timeouts(fd);
      break;
    }
    last_error = std::string("connect to ") + ep.host + ":" + ep.port + ": " + std::strerror(errno);
    ::close(fd);
    fd = -1;
  }
  ::freeaddrinfo(res);
  if (fd < 0 && err) *err = last_error;
  return fd;
}

bool read_all(int fd, std::string* out, std::string* err) {
  out->clear();
  char buf[8192];
  while (true) {
    ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n > 0) {
      if (out->size() + static_cast<std::size_t>(n) > kMaxResponseBytes) {
        if (err) *err = ctr("c.http.response_too_large");
        return false;
      }
      out->append(buf, static_cast<std::size_t>(n));
    } else if (n == 0) {
      return true;
    } else if (errno == EINTR) {
      continue;
    } else {
      if (err) *err = std::string("recv: ") + std::strerror(errno);
      return false;
    }
  }
}

bool decode_chunked(const std::string& raw, std::string* out, std::string* err) {
  out->clear();
  std::size_t pos = 0;
  while (true) {
    std::size_t line_end = raw.find("\r\n", pos);
    if (line_end == std::string::npos) {
      if (err) *err = ctrf("c.http.bad_response", "chunked");
      return false;
    }
    std::string size_line = trim(raw.substr(pos, line_end - pos));
    std::size_t semi = size_line.find(';');
    if (semi != std::string::npos) size_line = trim(size_line.substr(0, semi));
    if (size_line.empty()) {
      if (err) *err = "invalid chunk size";
      return false;
    }
    char* end = nullptr;
    errno = 0;
    unsigned long long size = std::strtoull(size_line.c_str(), &end, 16);
    if (errno != 0 || !end || *end != '\0') {
      if (err) *err = "invalid chunk size";
      return false;
    }
    pos = line_end + 2;
    if (size == 0) return true;
    if (pos + size > raw.size()) {
      if (err) *err = ctrf("c.http.bad_response", "truncated");
      return false;
    }
    out->append(raw, pos, static_cast<std::size_t>(size));
    pos += static_cast<std::size_t>(size);
    if (pos + 2 > raw.size() || raw[pos] != '\r' || raw[pos + 1] != '\n') {
      if (err) *err = ctrf("c.http.bad_response", "terminator");
      return false;
    }
    pos += 2;
  }
}

bool parse_response(const std::string& raw, HttpResponse* out, std::string* err) {
  std::size_t hdr_end = raw.find("\r\n\r\n");
  if (hdr_end == std::string::npos) {
    if (err) *err = ctrf("c.http.bad_response", "headers");
    return false;
  }
  std::string head = raw.substr(0, hdr_end);
  std::size_t pos = 0;
  bool first = true;
  while (pos <= head.size()) {
    std::size_t nl = head.find("\r\n", pos);
    std::string line =
        head.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (first) {
      first = false;
      std::istringstream is(line);
      std::string version;
      is >> version >> out->status;
      if (!starts_with(version, "HTTP/") || out->status <= 0) {
        if (err) *err = ctrf("c.http.bad_response", "status");
        return false;
      }
      std::getline(is, out->reason);
      out->reason = trim(out->reason);
    } else if (!line.empty()) {
      std::size_t colon = line.find(':');
      if (colon != std::string::npos) {
        out->headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
      }
    }
    if (nl == std::string::npos) break;
    pos = nl + 2;
  }

  std::string raw_body = raw.substr(hdr_end + 4);
  auto te = out->headers.find("transfer-encoding");
  if (te != out->headers.end() && lower(te->second).find("chunked") != std::string::npos) {
    return decode_chunked(raw_body, &out->body, err);
  }
  auto cl = out->headers.find("content-length");
  if (cl != out->headers.end()) {
    char* end = nullptr;
    errno = 0;
    unsigned long long n = std::strtoull(cl->second.c_str(), &end, 10);
    if (errno != 0 || !end || *end != '\0') {
      if (err) *err = ctrf("c.http.bad_response", "Content-Length");
      return false;
    }
    if (raw_body.size() < n) {
      if (err) *err = ctrf("c.http.bad_response", "body");
      return false;
    }
    out->body = raw_body.substr(0, static_cast<std::size_t>(n));
    return true;
  }
  out->body = std::move(raw_body);
  return true;
}

}  // namespace

bool parse_endpoint(const std::string& raw, Endpoint* out, std::string* err) {
  if (!out) return false;
  *out = Endpoint{};
  if (raw.empty()) {
    if (err) *err = ctr("c.http.empty_address");
    return false;
  }
  if (starts_with(raw, "unix:")) {
    out->unix_socket = true;
    std::string path = starts_with(raw, "unix://") ? raw.substr(7) : raw.substr(5);
    if (path.empty()) {
      if (err) *err = ctr("c.http.unix_path");
      return false;
    }
    out->socket_path = path;
    out->host = "localhost";
    return true;
  }
  if (starts_with(raw, "https://")) {
    if (err) {
      *err = ctr("c.http.https");
    }
    return false;
  }
  if (!starts_with(raw, "http://")) {
    if (err) *err = ctr("c.http.scheme");
    return false;
  }
  std::string rest = raw.substr(7);
  std::size_t slash = rest.find('/');
  std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
  std::string path = slash == std::string::npos ? "" : rest.substr(slash);
  if (authority.empty()) {
    if (err) *err = ctr("c.http.no_host");
    return false;
  }
  if (path == "/") path.clear();
  if (!path.empty() && path.back() == '/') path.pop_back();
  if (path.find('?') != std::string::npos || path.find('#') != std::string::npos) {
    if (err) *err = ctr("c.http.query");
    return false;
  }

  std::string host;
  std::string port;
  if (authority.front() == '[') {
    std::size_t close = authority.find(']');
    if (close == std::string::npos) {
      if (err) *err = ctr("c.http.ipv6_unterminated");
      return false;
    }
    host = authority.substr(1, close - 1);
    if (close + 1 < authority.size()) {
      if (authority[close + 1] != ':') {
        if (err) *err = ctr("c.http.ipv6_chars");
        return false;
      }
      port = authority.substr(close + 2);
    }
  } else {
    std::size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
      // A bare IPv6 address without brackets is ambiguous; reject it.
      if (authority.find(':') != colon) {
        if (err) *err = ctr("c.http.ipv6_brackets");
        return false;
      }
      host = authority.substr(0, colon);
      port = authority.substr(colon + 1);
    } else {
      host = authority;
    }
  }
  if (host.empty()) {
    if (err) *err = ctr("c.http.no_host");
    return false;
  }
  auto has_bad_chars = [](const std::string& s) {
    for (unsigned char c : s) {
      if (c < 0x20 || c == 0x7f || c == ' ' || c == '\t') return true;
    }
    return false;
  };
  if (has_bad_chars(host) || has_bad_chars(path)) {
    if (err) *err = ctr("c.http.bad_chars");
    return false;
  }
  if (port.empty()) port = "80";
  char* end = nullptr;
  errno = 0;
  long p = std::strtol(port.c_str(), &end, 10);
  if (errno != 0 || !end || *end != '\0' || p <= 0 || p > 65535) {
    if (err) *err = ctrf("c.http.bad_port", port);
    return false;
  }
  out->host = host;
  out->port = std::to_string(p);
  out->base_path = path;
  return true;
}

bool write_all(int fd, const char* data, std::size_t size, std::string* err) {
  std::size_t off = 0;
  while (off < size) {
    ssize_t n = ::send(fd, data + off, size - off, MSG_NOSIGNAL);
    if (n > 0) {
      off += static_cast<std::size_t>(n);
    } else if (n < 0 && errno == EINTR) {
      continue;
    } else {
      if (err) *err = std::string("send: ") + std::strerror(errno);
      return false;
    }
  }
  return true;
}

bool http_request_stream(const Endpoint& ep, const std::string& method, const std::string& path,
                         const std::vector<std::pair<std::string, std::string>>& headers,
                         std::uint64_t content_length, const BodyWriter& writer,
                         HttpResponse* out, std::string* err) {
  if (!out) return false;
  *out = HttpResponse{};
  int fd = connect_endpoint(ep, err);
  if (fd < 0) return false;

  std::ostringstream head;
  head << method << " " << path << " HTTP/1.1\r\n";
  head << "Host: " << host_header(ep) << "\r\n";
  head << "Connection: close\r\n";
  head << "Accept: application/json\r\n";
  head << "User-Agent: rpp-client\r\n";
  for (const auto& [k, v] : headers) head << k << ": " << v << "\r\n";
  if (content_length > 0 || method == "POST" || method == "PUT") {
    head << "Content-Length: " << content_length << "\r\n";
  }
  head << "\r\n";
  std::string header_str = head.str();
  if (!write_all(fd, header_str.data(), header_str.size(), err)) {
    ::close(fd);
    return false;
  }
  if (writer && content_length > 0) {
    if (!writer(fd, err)) {
      ::close(fd);
      return false;
    }
  }

  std::string raw;
  bool read_ok = read_all(fd, &raw, err);
  ::close(fd);
  if (!read_ok) return false;
  return parse_response(raw, out, err);
}

bool http_request(const Endpoint& ep, const std::string& method, const std::string& path,
                  const std::vector<std::pair<std::string, std::string>>& headers,
                  std::string_view body, HttpResponse* out, std::string* err) {
  BodyWriter writer;
  if (!body.empty()) {
    writer = [body](int fd, std::string* werr) {
      return write_all(fd, body.data(), body.size(), werr);
    };
  }
  return http_request_stream(ep, method, path, headers, body.size(), writer, out, err);
}

std::string url_encode(std::string_view s) {
  static const char* kHex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xf]);
      out.push_back(kHex[c & 0xf]);
    }
  }
  return out;
}

}  // namespace rpp::client
