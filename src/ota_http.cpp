#include "molt/ota_http.hpp"

namespace ota {
namespace {

#ifndef MOLT_HOST_BUILD
RequestHeadersHook g_headers_hook = nullptr;
#endif

// Position of the ':' that starts a port in `authority`, given where its
// host begins, or npos when there is none. The last ':' in the authority is
// the port separator -- a userinfo component ("user:pass@host") can contain
// an earlier colon, which is why this is rfind rather than find, and why a
// colon found before `host_start` (i.e. inside or before the "://" itself)
// doesn't count.
std::size_t port_colon(std::string_view authority, std::size_t host_start) {
  const std::size_t colon = authority.rfind(':');
  if (colon == std::string_view::npos || colon < host_start) {
    return std::string_view::npos;
  }
  return colon;
}

// True when `authority` (a "scheme://..." span, as produced by
// url_authority or by strip_default_port applied to one) has a non-empty
// host between the "://" and wherever the host ends -- the port colon, or
// the end of the authority when there is no port. This is url_authority's
// own rejection of a hostless authority, factored out so same_authority can
// apply it again after strip_default_port -- stripping a ":<port>" can turn
// "scheme://:port" into the same hostless "scheme://" shape url_authority
// already rejects, and there must be exactly one definition of that shape,
// not two that can drift apart. Checking for *any* character after "://"
// isn't that definition: "scheme://:8443" has characters there and no host.
bool has_host(std::string_view authority) {
  const std::size_t scheme_end = authority.find("://");
  if (scheme_end == std::string_view::npos) return false;
  const std::size_t host_start = scheme_end + 3;
  const std::size_t colon = port_colon(authority, host_start);
  const std::size_t host_end =
      colon == std::string_view::npos ? authority.size() : colon;
  return host_end > host_start;
}

// `authority` with a trailing ":<port>" removed when that port is the
// default for `authority`'s own scheme (443 for https, 80 for http).
// "https://host:8443" and "http://host:443" are untouched -- 8443 isn't
// https's default, and 443 isn't http's. The result is a subview of
// `authority`, so it stays valid exactly as long as `authority` does.
std::string_view strip_default_port(std::string_view authority) {
  const std::size_t scheme_end = authority.find("://");
  if (scheme_end == std::string_view::npos) return authority;
  const std::string_view scheme = authority.substr(0, scheme_end);
  const std::size_t host_start = scheme_end + 3;
  const std::size_t colon = port_colon(authority, host_start);
  if (colon == std::string_view::npos) return authority;
  const std::string_view port = authority.substr(colon + 1);
  std::string_view default_port;
  if (scheme == "https") {
    default_port = "443";
  } else if (scheme == "http") {
    default_port = "80";
  } else {
    return authority;
  }
  return port == default_port ? authority.substr(0, colon) : authority;
}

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
  return has_host(authority) ? authority : std::string_view{};
}

bool same_authority(std::string_view a, std::string_view b) {
  const std::string_view left = strip_default_port(url_authority(a));
  const std::string_view right = strip_default_port(url_authority(b));
  // Re-check for a host after stripping: stripping the port is the only
  // thing that can turn a parsed authority hostless, e.g. "https://:443"
  // stripping down to "https://".
  if (!has_host(left) || !has_host(right)) return false;
  return left == right;
}

}  // namespace ota
