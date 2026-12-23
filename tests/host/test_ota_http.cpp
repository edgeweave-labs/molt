#include "molt/ota_http.hpp"

#include "test_support.hpp"

#include <cstring>
#include <iterator>
#include <string>

// The list open_following_redirects drops on a cross-authority redirect --
// pinned so a future edit can't quietly drop or add a header without a test
// noticing. Exactly these three: the standard credential-bearing headers, no
// more and no fewer.
HOST_TEST(ota_http_credential_header_list_is_the_three_standard_ones) {
  EXPECT_EQ(std::size(molt::ota::kCredentialHeaders), static_cast<std::size_t>(3));
  EXPECT_TRUE(std::strcmp(molt::ota::kCredentialHeaders[0], "Authorization") == 0);
  EXPECT_TRUE(std::strcmp(molt::ota::kCredentialHeaders[1], "Proxy-Authorization") ==
              0);
  EXPECT_TRUE(std::strcmp(molt::ota::kCredentialHeaders[2], "Cookie") == 0);
}

// The reason this exists: a firmware host that redirects sends the request on
// to somewhere else, and an Authorization header carried across that hop hands
// the credential to a third party. GitHub's own asset URLs redirect to
// release-assets.githubusercontent.com, so this is the common case, not the
// exotic one.
HOST_TEST(ota_http_authority_is_scheme_host_and_port) {
  EXPECT_EQ(std::string(molt::ota::url_authority("https://example.com/firmware.bin")),
            std::string("https://example.com"));
  EXPECT_EQ(std::string(molt::ota::url_authority("https://example.com:8443/a/b?c=d")),
            std::string("https://example.com:8443"));
  // No path at all is still a URL.
  EXPECT_EQ(std::string(molt::ota::url_authority("https://example.com")),
            std::string("https://example.com"));
  // Nothing recognisable yields nothing, rather than a guess.
  EXPECT_TRUE(molt::ota::url_authority("not a url").empty());
  EXPECT_TRUE(molt::ota::url_authority("").empty());
}

HOST_TEST(ota_http_same_authority_distinguishes_the_hops_that_matter) {
  EXPECT_TRUE(molt::ota::same_authority("https://h.example/a", "https://h.example/b"));
  // A different host is the case the header must be dropped for.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "https://cdn.example/a"));
  // A downgrade to plaintext is a different authority even on the same host.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "http://h.example/a"));
  // A subdomain is not the same host.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "https://x.h.example/a"));
  // Two unparseable strings must not compare equal by both being empty.
  EXPECT_TRUE(!molt::ota::same_authority("nonsense", "nonsense"));
  // A trailing dot on the host is a different literal host.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "https://h.example./a"));
  // Userinfo makes it a different authority.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "https://u@h.example/a"));
  // Case differs.
  EXPECT_TRUE(!molt::ota::same_authority("https://h.example/a", "https://H.example/a"));
}

// esp_http_client_get_url always formats the URL with an explicit port
// (snprintf("%s://%s:%d%s", ...)), so a caller's port-less original_url would
// never match a same-host redirect without normalising the default port
// away. ":443" and no port over https are the same endpoint by definition,
// so treating them as equal is correct, not permissive -- unlike a genuinely
// different authority, there's no ambiguity to be conservative about.
HOST_TEST(ota_http_same_authority_normalises_the_default_port) {
  // The bug being fixed: a same-host https redirect must not lose the
  // credential just because get_url spells out ":443".
  EXPECT_TRUE(molt::ota::same_authority("https://h/a", "https://h:443/b"));
  EXPECT_TRUE(molt::ota::same_authority("http://h/a", "http://h:80/b"));
  // 443 is not http's default, and 80 is not https's: no cross-scheme
  // normalisation.
  EXPECT_TRUE(!molt::ota::same_authority("http://h/a", "http://h:443/b"));
  EXPECT_TRUE(!molt::ota::same_authority("https://h/a", "https://h:80/b"));
  // A real non-default port is still a real difference...
  EXPECT_TRUE(!molt::ota::same_authority("https://h:8443/a", "https://h/b"));
  // ...but matches itself.
  EXPECT_TRUE(molt::ota::same_authority("https://h:8443/a", "https://h:8443/b"));
  // Scheme still matters even when the host is identical.
  EXPECT_TRUE(!molt::ota::same_authority("http://h/a", "https://h/b"));
}

// Stripping a default port must not be able to manufacture the hostless
// authority url_authority itself rejects. "https://:443" passes
// url_authority's own guard (there are characters after "://"), but once
// strip_default_port removes ":443" what's left is "https://" -- exactly the
// hostless shape the guard exists to reject -- so same_authority must
// re-check for a host after stripping, not only before.
HOST_TEST(ota_http_same_authority_rejects_a_host_stripped_hostless) {
  EXPECT_TRUE(!molt::ota::same_authority("https://:443/a", "https://:443/b"));
  EXPECT_TRUE(!molt::ota::same_authority("http://:80/a", "http://:80/b"));
  EXPECT_TRUE(!molt::ota::same_authority("https://:443/a", "https://h/b"));
  // The fix this normalisation exists for must still hold: a real host with
  // an explicit default port still matches the same host without one.
  EXPECT_TRUE(molt::ota::same_authority("https://h/a", "https://h:443/b"));
}

// A hostless authority is hostless regardless of what, if anything, occupies
// the characters after "://" -- a non-default port, no port at all, or (the
// case above) a default port that strip_default_port removes. has_host must
// check for an actual host, not merely for characters being present.
HOST_TEST(ota_http_same_authority_rejects_hostless_regardless_of_port) {
  // No default-port stripping applies here, so this exercises has_host's own
  // check directly rather than the post-strip re-check above.
  EXPECT_TRUE(!molt::ota::same_authority("https://:8443/a", "https://:8443/b"));
  // No port at all -- "https:///a" has nothing between "://" and "/".
  EXPECT_TRUE(!molt::ota::same_authority("https:///a", "https:///b"));
}

// strip_default_port compares the port as a whole string against "443" or
// "80", so a near-miss must not be treated as the default: zero-padded,
// containing the default as a substring, or a truncation of it.
HOST_TEST(ota_http_same_authority_does_not_fuzzy_match_the_default_port) {
  EXPECT_TRUE(!molt::ota::same_authority("https://h:0443/a", "https://h/b"));
  EXPECT_TRUE(!molt::ota::same_authority("https://h:4433/a", "https://h/b"));
  EXPECT_TRUE(!molt::ota::same_authority("https://h:44/a", "https://h:443/b"));
}

// Default-port stripping must be symmetric and must not care what, if
// anything, follows the authority. If either side's explicit ":443"/":80"
// only got stripped in one direction, or stripping broke on an authority
// that runs to the end of the string (or to a '?' or '#' rather than a '/'),
// these would start comparing "different" for hosts that are in fact the
// same endpoint.
HOST_TEST(ota_http_same_authority_normalises_the_default_port_at_every_authority_boundary) {
  // Both sides spelling out the default explicitly must still match --
  // stripping isn't only ever applied to one side of the comparison.
  EXPECT_TRUE(molt::ota::same_authority("https://h:443/a", "https://h:443/b"));
  // The already-tested http-default shape, with the explicit port on the
  // other argument -- stripping can't be an artifact of argument order.
  EXPECT_TRUE(molt::ota::same_authority("http://h:80/a", "http://h/b"));
  // No path at all: the authority runs to the end of the string, not to a
  // '/'. url_authority's end-of-authority-is-end-of-string case has to
  // survive strip_default_port too.
  EXPECT_TRUE(molt::ota::same_authority("https://h:443", "https://h"));
  // A query with no path: the authority ends at '?', not '/'.
  EXPECT_TRUE(molt::ota::same_authority("https://h:443?q", "https://h?q"));
  // A fragment with no path: the authority ends at '#', not '/'.
  EXPECT_TRUE(molt::ota::same_authority("https://h:443#f", "https://h#f"));
}

// port_colon locates the port with rfind(':'), which would misidentify a
// colon inside a bracketed IPv6 literal or a userinfo password as the port
// separator if it weren't first skipping past both. These pin the correct
// behaviour directly: an IPv6 literal's own colons are never mistaken for a
// port, and default-port stripping still reaches through a userinfo
// component to the real port colon after it.
HOST_TEST(ota_http_same_authority_handles_ipv6_literals) {
  // A non-default port is still real on an IPv6 literal.
  EXPECT_TRUE(molt::ota::same_authority("https://[::1]:8443/a", "https://[::1]:8443/b"));
  // The default port strips away for an IPv6 literal exactly as it does for
  // a name -- the fix this suite exists for must reach this shape too.
  EXPECT_TRUE(molt::ota::same_authority("https://[::1]:443/a", "https://[::1]/b"));
  // Two different literals are two different hosts.
  EXPECT_TRUE(!molt::ota::same_authority("https://[::1]/a", "https://[::2]/b"));
  // A literal is never the same host as a name, even unadorned.
  EXPECT_TRUE(!molt::ota::same_authority("https://[::1]/a", "https://h/b"));
}

HOST_TEST(ota_http_same_authority_handles_userinfo_with_password) {
  // Userinfo carrying a password is still userinfo: deliberately different,
  // same as the bare-username case already covered above.
  EXPECT_TRUE(!molt::ota::same_authority("https://u:p@h/a", "https://h/b"));
  // Identical userinfo-with-password authorities still match each other.
  EXPECT_TRUE(molt::ota::same_authority("https://u:p@h/a", "https://u:p@h/b"));
  // Default-port stripping must find the real port colon that comes after
  // the userinfo, not the password's colon -- otherwise this would either
  // strip nothing (leaving ":443" unmatched against no port) or strip the
  // wrong substring.
  EXPECT_TRUE(molt::ota::same_authority("https://u:p@h:443/a", "https://u:p@h/b"));
}

// has_host accepted "[]" -- an empty pair of IPv6 brackets -- as a host,
// because its non-empty check only ever asked whether *some* character sat
// between "://" and the port, not whether the bracketed literal itself had
// anything inside it. That let strip_default_port turn two differently
// malformed, unparseable authorities into the identical string "https://[]",
// so same_authority answered "same" -- exactly the "we couldn't parse it, so
// hand over the credential" failure the empty-authority guard above exists
// to prevent. If has_host regresses to accepting empty brackets again, both
// of these go back to comparing equal.
HOST_TEST(ota_http_same_authority_rejects_empty_ipv6_brackets) {
  // The default port strips off one side but not the other unless both are
  // first recognised as hostless -- if it strips, "https://[]:443" and
  // "https://[]" become byte-identical and this wrongly reports "same".
  EXPECT_TRUE(!molt::ota::same_authority("https://[]:443/a", "https://[]/b"));
  // Pinned separately: the bug only surfaced when both sides were
  // identically malformed, with no port on either side to strip.
  EXPECT_TRUE(!molt::ota::same_authority("https://[]/a", "https://[]/b"));
}
