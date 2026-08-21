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
  // An explicit port is treated as different from the implicit one. That is
  // conservative rather than correct -- 443 and no port are the same endpoint
  // -- and conservative here means dropping a header that did not need
  // dropping, which costs a 401 at worst. The other direction leaks a token.
  EXPECT_TRUE(!ota::same_authority("https://h.example/a", "https://h.example:443/a"));
  // Two unparseable strings must not compare equal by both being empty.
  EXPECT_TRUE(!ota::same_authority("nonsense", "nonsense"));
}
