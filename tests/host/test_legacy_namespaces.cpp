// A project that never heard of molt:: and only uses the pre-rename short
// names. It must still build and behave the same, with a deprecation prompt
// pointing at the new names. (Built with -Wno-error=deprecated-declarations:
// the warnings are the point, failures are not.)
#include "molt/ota_version.hpp"
#include "molt/remote_log.hpp"
#include "molt/reset_reason.hpp"

#include "test_support.hpp"

#include <cstdint>
#include <string>

HOST_TEST(legacy_short_namespaces_still_work) {
  EXPECT_TRUE(ota::is_newer("2.0.0", "1.9.9"));
  EXPECT_TRUE(!ota::is_newer("1.9.9", "2.0.0"));

  // The ring store type is still reachable under the old name. No behaviour
  // asserted here: other cases in this binary install the ring, so any
  // global state read would depend on their order.
  static remote_log::PersistentStore<64> store;
  (void)store;
  (void)remote_log::boot_count();  // value depends on case order; the call itself is the check

  // The fake device reports a power-on reset.
  EXPECT_TRUE(std::string(reset_reason::name()) == "power_on");
}
