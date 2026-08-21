#pragma once

#include <string_view>

// esp_http_client_handle_t is the honest type for this hook: Molt is an
// ESP-IDF library and a consumer is already holding one. Wrapping it in a
// name-and-value list would be more code and less capability.
//
// MOLT_HOST_BUILD is defined by tests/host, where no ESP-IDF exists. Only the
// pure declarations below are visible there.
#ifndef MOLT_HOST_BUILD
#include <esp_http_client.h>
#endif

namespace ota {

#ifndef MOLT_HOST_BUILD
// Called once per request, immediately after the client is created and before
// it is opened, so a device can attach whatever its firmware host requires --
// typically an Authorization header.
//
// Null is the default and is a no-op: a host that needs no credential needs no
// hook.
using RequestHeadersHook = void (*)(esp_http_client_handle_t);

void set_request_headers_hook(RequestHeadersHook hook);

// Applies the hook if one is set. Called by every request Molt makes.
void apply_request_headers(esp_http_client_handle_t client);
#endif

// The "scheme://host[:port]" span of a URL, or empty when there is nothing
// recognisable. A view into `url`; it does not outlive it.
std::string_view url_authority(std::string_view url);

// True when two URLs address the same scheme, host and port.
//
// This gates whether a credential may cross a redirect. Two unparseable URLs
// are never "the same": an empty authority means we could not tell, and
// answering true there would hand a token to whatever we failed to parse.
//
// An explicit :443 is treated as different from an implicit one. That is
// conservative rather than strictly correct, and it is the right direction:
// the cost is a header dropped when it need not have been, which is a 401. The
// other direction is a leaked credential.
bool same_authority(std::string_view a, std::string_view b);

}  // namespace ota
