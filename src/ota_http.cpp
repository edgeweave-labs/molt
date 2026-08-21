#include "molt/ota_http.hpp"

namespace ota {
namespace {

#ifndef MOLT_HOST_BUILD
RequestHeadersHook g_headers_hook = nullptr;
#endif

}  // namespace

#ifndef MOLT_HOST_BUILD
void set_request_headers_hook(RequestHeadersHook hook) {
  g_headers_hook = hook;
}

void apply_request_headers(esp_http_client_handle_t client) {
  if (g_headers_hook != nullptr && client != nullptr) g_headers_hook(client);
}
#endif

std::string_view url_authority(std::string_view url) {
  const std::size_t scheme_end = url.find("://");
  if (scheme_end == std::string_view::npos) return {};
  const std::size_t host_start = scheme_end + 3;
  if (host_start >= url.size()) return {};
  // The authority ends at the first of path, query or fragment, or at the end
  // of the string when there is none.
  const std::size_t end = url.find_first_of("/?#", host_start);
  const std::string_view authority =
      end == std::string_view::npos ? url : url.substr(0, end);
  // "https://" with nothing after it is not an authority.
  return authority.size() > host_start ? authority : std::string_view{};
}

bool same_authority(std::string_view a, std::string_view b) {
  const std::string_view left = url_authority(a);
  const std::string_view right = url_authority(b);
  if (left.empty() || right.empty()) return false;
  return left == right;
}

}  // namespace ota
