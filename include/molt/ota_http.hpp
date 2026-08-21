#pragma once

#include <cstddef>
#include <string>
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

// Header names Molt strips before continuing across a redirect that leaves
// the original authority (see same_authority): the standard
// credential-bearing headers, and the only ones Molt can withhold without a
// consumer telling it what it set.
//
// One place, not three: both open_following_redirects (used by pull_from_url
// and check_http_manifest) and this comment point here rather than each
// naming its own list.
inline constexpr const char* kCredentialHeaders[] = {
    "Authorization", "Proxy-Authorization", "Cookie"};
inline constexpr std::size_t kCredentialHeaderCount = 3;

#ifndef MOLT_HOST_BUILD
// Called once per request, immediately after the client is created and before
// it is opened, so a device can attach a credential its firmware host
// requires.
//
// This hook is for credentials Molt knows how to withhold: on a redirect that
// leaves the original authority, Molt deletes Authorization,
// Proxy-Authorization and Cookie (kCredentialHeaders, above) before
// continuing. A consumer that attaches a credential under any other header
// name -- an API key, say, under "X-Api-Key" -- is responsible for
// withholding it themselves on a cross-authority redirect: Molt cannot know a
// header it did not set is a credential, so it cannot strip what it does not
// recognise.
//
// (If a consumer ever needs a non-standard credential header withheld too,
// the honest fix is a hook that reports back what it set, so this can drop
// exactly that -- not another entry in kCredentialHeaders. That changes this
// typedef's signature, which is why it stays a comment until a consumer
// actually needs it.)
//
// Null is the default and is a no-op: a host that needs no credential needs no
// hook.
using RequestHeadersHook = void (*)(esp_http_client_handle_t);

void set_request_headers_hook(RequestHeadersHook hook);

// Applies the hook if one is set. Called by every request Molt makes.
void apply_request_headers(esp_http_client_handle_t client);

// Opens `client`, following redirects, and leaves it positioned to read the
// body. Returns the final status code, or a negative value if the request
// could not be made at all.
//
// esp_http_client only follows redirects inside esp_http_client_perform();
// the open/fetch_headers/read path a streaming feeder needs never reaches
// that code, so a 301/302/303/307/308 would otherwise arrive as the response
// itself. esp_http_client_set_redirection is IDF's own function for the URL
// rewriting, so that part is not reimplemented here.
//
// `original_url` is what the caller asked for. Any redirect away from its
// authority must not carry the caller's credentials with it: the headers the
// hook attached are for the firmware host, and a redirect target is by
// definition somewhere else. GitHub redirects release assets to a separate
// object store that rejects a forwarded Authorization header anyway, so
// keeping it would break the common case as well as leak it.
//
// Shared by pull_from_url and check_http_manifest: both stream a request
// through this exact open/fetch_headers/read path, and a redirect in front of
// either -- a bucket, a CDN, a moved host -- has to be followed the same way.
int open_following_redirects(esp_http_client_handle_t client,
                             const std::string& original_url);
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
// A default port is normalised away per scheme (":443" for https, ":80" for
// http) before comparing: "host" and "host:443" over https are the same
// endpoint by definition, not an ambiguous case, so treating them as equal
// costs nothing. This isn't optional -- esp_http_client_get_url always
// formats the URL with an explicit port, so without this normalisation every
// redirect, including one that stays on the original host, would compare
// unequal to the caller's port-less original_url and drop the credential on
// the very first hop. Any other port, or the same port under the wrong
// scheme (":443" under http, ":80" under https), stays different.
//
// Everything else about this comparison is still deliberately strict: case
// on scheme or host, a trailing dot on the host, and a userinfo component all
// make an authority different, because those really are ambiguous rather
// than definitionally equal. A scheme downgrade is still a different
// authority. The remaining strictness is the right direction: the cost of an
// unnecessary drop is a header dropped when it need not have been, which is a
// 401, and the other direction is a leaked credential.
bool same_authority(std::string_view a, std::string_view b);

}  // namespace ota
