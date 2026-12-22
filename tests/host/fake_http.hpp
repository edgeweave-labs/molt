#pragma once

#include <map>
#include <string>
#include <vector>

// A small web behind esp_http_client: each URL has one answer. Follows what
// ESP-IDF v5.5.2's client does where Molt depends on it: body bytes that came in
// with the headers wait in a buffer that only a change of host or port empties,
// a request line longer than buffer_size_tx is not sent, get_url always names a
// port, headers stay until deleted, and a user name turns into an Authorization
// header again for every request.
namespace fake {

struct Answer {
  int status = 200;
  std::string location;
  std::string body;
  long long announced_length = -2;  // Content-Length; -2: the body's own, -1: chunked
  bool cut_short = false;           // the connection ends after `body`
};

struct Request {
  std::string url;
  std::map<std::string, std::string> headers;
};

void web(const std::map<std::string, Answer>& answers);
const std::vector<Request>& requests();

}  // namespace fake
