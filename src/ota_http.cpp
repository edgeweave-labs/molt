#include "molt/ota_http.hpp"

#ifndef MOLT_HOST_BUILD
#include <esp_log.h>
#endif

namespace ota {
namespace {

#ifndef MOLT_HOST_BUILD
constexpr char kTag[] = "ota";

RequestHeadersHook g_headers_hook = nullptr;

// Deletes every header in kCredentialHeaders from `client`. The only place
// that does this, so pull_from_url and check_http_manifest cannot drift into
// stripping different things on a cross-authority redirect.
void drop_credential_headers(esp_http_client_handle_t client) {
  for (const char* header : kCredentialHeaders) {
    esp_http_client_delete_header(client, header);
  }
}
#endif

// `host_start` moved past a userinfo component, if `authority` has one:
// "user:pass@host" ends its userinfo at '@', and any colon at or before it
// (e.g. a password) is not a port separator nor part of a host. There is at
// most one '@' in an authority, so rfind and find agree here. Shared by
// port_colon (to find the real port colon) and has_host (to find where a
// bracketed IPv6 literal would begin), so the two agree on where userinfo
// ends without maintaining that agreement by hand.
std::size_t skip_userinfo(std::string_view authority, std::size_t host_start) {
  const std::size_t at = authority.rfind('@');
  if (at != std::string_view::npos && at >= host_start) {
    return at + 1;
  }
  return host_start;
}

// Position of the ':' that starts a port in `authority`, given where its
// host begins, or npos when there is none. Two things ahead of the port can
// themselves contain a colon that is not it, so both are skipped first: a
// userinfo component, and a bracketed IPv6 literal ("[::1]" -- every colon
// inside the brackets). What remains has at most one colon, the port
// separator.
std::size_t port_colon(std::string_view authority, std::size_t host_start) {
  host_start = skip_userinfo(authority, host_start);
  // A bracketed IPv6 literal's colons are part of the address, not a port
  // separator -- skip past the closing ']'.
  if (host_start < authority.size() && authority[host_start] == '[') {
    const std::size_t close = authority.find(']', host_start);
    if (close == std::string_view::npos) return std::string_view::npos;
    host_start = close + 1;
  }
  return authority.find(':', host_start);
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
//
// A bracketed literal is a second way "characters are there and no host"
// can happen: "[]" is a pair of brackets around nothing, not an address --
// with or without userinfo in front of it, and whether or not a port
// follows. That is checked explicitly, because the general non-empty check
// below can't tell "[]" apart from a real literal; both are non-empty spans
// once a port (if any) is excluded.
bool has_host(std::string_view authority) {
  const std::size_t scheme_end = authority.find("://");
  if (scheme_end == std::string_view::npos) return false;
  const std::size_t host_start = scheme_end + 3;
  const std::size_t bracket_start = skip_userinfo(authority, host_start);
  if (bracket_start + 1 < authority.size() &&
      authority[bracket_start] == '[' && authority[bracket_start + 1] == ']') {
    return false;
  }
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

int open_following_redirects(esp_http_client_handle_t client,
                             const std::string& original_url) {
  constexpr int kMaxRedirects = 5;
  bool credentials_attached = true;
  for (int attempt = 0; attempt <= kMaxRedirects; ++attempt) {
    if (esp_http_client_open(client, 0) != ESP_OK) return -1;
    esp_http_client_fetch_headers(client);
    const int status = esp_http_client_get_status_code(client);
    const bool redirect = status == 301 || status == 302 || status == 303 ||
                          status == 307 || status == 308;
    if (!redirect) return status;
    if (esp_http_client_set_redirection(client) != ESP_OK) return status;

    if (credentials_attached) {
      // set_redirection has already rewritten the client's URL, so this reads
      // where the next request is actually going rather than where the
      // Location header claimed.
      char next[512] = {};
      const bool readable =
          esp_http_client_get_url(client, next, sizeof(next)) == ESP_OK;
      // Unreadable counts as "somewhere else". Guessing in the other
      // direction is what this whole branch exists to avoid.
      if (!readable) {
        drop_credential_headers(client);
        credentials_attached = false;
        ESP_LOGI(kTag, "could not read the redirect target; dropped the "
                       "credential headers");
      } else if (!same_authority(original_url, next)) {
        drop_credential_headers(client);
        credentials_attached = false;
        ESP_LOGI(kTag, "redirect leaves the firmware host; dropped the "
                       "credential headers");
      }
    }

    // The body of the redirect response has to be drained before the socket
    // can carry the next request.
    esp_http_client_close(client);
    ESP_LOGI(kTag, "following HTTP %d redirect", status);
  }
  ESP_LOGE(kTag, "too many redirects");
  return -1;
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
