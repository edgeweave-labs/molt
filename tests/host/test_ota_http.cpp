#include "molt/ota_http.hpp"

#include "test_support.hpp"

#include <string>

// The reason this exists: a firmware host that redirects sends the request on
// to somewhere else, and an Authorization header carried across that hop hands
// the credential to a third party. GitHub's own asset URLs redirect to
// release-assets.githubusercontent.com, so this is the common case, not the
// exotic one.
HOST_TEST(ota_http_authority_is_scheme_host_and_port) {
  EXPECT_EQ(std::string(ota::url_authority("https://example.com/firmware.bin")),
            std::string("https://example.com"));
  EXPECT_EQ(std::string(ota::url_authority("https://example.com:8443/a/b?c=d")),
            std::string("https://example.com:8443"));
  // No path at all is still a URL.
  EXPECT_EQ(std::string(ota::url_authority("https://example.com")),
            std::string("https://example.com"));
  // Nothing recognisable yields nothing, rather than a guess.
  EXPECT_TRUE(ota::url_authority("not a url").empty());
  EXPECT_TRUE(ota::url_authority("").empty());
}

HOST_TEST(ota_http_same_authority_distinguishes_the_hops_that_matter) {
  EXPECT_TRUE(ota::same_authority("https://h.example/a", "https://h.example/b"));
  // A different host is the case the header must be dropped for.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://cdn.example/a"));
  // A downgrade to plaintext is a different authority even on the same host.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "http://h.example/a"));
  // A subdomain is not the same host.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://x.h.example/a"));
  // Two unparseable strings must not compare equal by both being empty.
  EXPECT_TRUE(!ota::same_authority("nonsense", "nonsense"));
  // A trailing dot on the host is a different literal host.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://h.example./a"));
  // Userinfo makes it a different authority.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://u@h.example/a"));
  // Case differs.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://H.example/a"));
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
  EXPECT_TRUE(ota::same_authority("https://h/a", "https://h:443/b"));
  EXPECT_TRUE(ota::same_authority("http://h/a", "http://h:80/b"));
  // 443 is not http's default, and 80 is not https's: no cross-scheme
  // normalisation.
  EXPECT_TRUE(!ota::same_authority("http://h/a", "http://h:443/b"));
  EXPECT_TRUE(!ota::same_authority("https://h/a", "https://h:80/b"));
  // A real non-default port is still a real difference...
  EXPECT_TRUE(!ota::same_authority("https://h:8443/a", "https://h/b"));
  // ...but matches itself.
  EXPECT_TRUE(ota::same_authority("https://h:8443/a", "https://h:8443/b"));
  // Scheme still matters even when the host is identical.
  EXPECT_TRUE(!ota::same_authority("http://h/a", "https://h/b"));
}

// Stripping a default port must not be able to manufacture the hostless
// authority url_authority itself rejects. "https://:443" passes
// url_authority's own guard (there are characters after "://"), but once
// strip_default_port removes ":443" what's left is "https://" -- exactly the
// hostless shape the guard exists to reject -- so same_authority must
// re-check for a host after stripping, not only before.
HOST_TEST(ota_http_same_authority_rejects_a_host_stripped_hostless) {
  EXPECT_TRUE(!ota::same_authority("https://:443/a", "https://:443/b"));
  EXPECT_TRUE(!ota::same_authority("http://:80/a", "http://:80/b"));
  EXPECT_TRUE(!ota::same_authority("https://:443/a", "https://h/b"));
  // The fix this normalisation exists for must still hold: a real host with
  // an explicit default port still matches the same host without one.
  EXPECT_TRUE(ota::same_authority("https://h/a", "https://h:443/b"));
}

// A hostless authority is hostless regardless of what, if anything, occupies
// the characters after "://" -- a non-default port, no port at all, or (the
// case above) a default port that strip_default_port removes. has_host must
// check for an actual host, not merely for characters being present.
HOST_TEST(ota_http_same_authority_rejects_hostless_regardless_of_port) {
  // No default-port stripping applies here, so this exercises has_host's own
  // check directly rather than the post-strip re-check above.
  EXPECT_TRUE(!ota::same_authority("https://:8443/a", "https://:8443/b"));
  // No port at all -- "https:///a" has nothing between "://" and "/".
  EXPECT_TRUE(!ota::same_authority("https:///a", "https:///b"));
}

// strip_default_port compares the port as a whole string against "443" or
// "80", so a near-miss must not be treated as the default: zero-padded,
// containing the default as a substring, or a truncation of it.
HOST_TEST(ota_http_same_authority_does_not_fuzzy_match_the_default_port) {
  EXPECT_TRUE(!ota::same_authority("https://h:0443/a", "https://h/b"));
  EXPECT_TRUE(!ota::same_authority("https://h:4433/a", "https://h/b"));
  EXPECT_TRUE(!ota::same_authority("https://h:44/a", "https://h:443/b"));
}
