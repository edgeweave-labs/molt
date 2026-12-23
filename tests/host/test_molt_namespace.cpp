// A consumer that already owns the short names. This project has its own
// global `ota`, `remote_log` and `reset_reason` with the same member names
// Molt used to claim, and it must still build next to Molt's new names.
//
// MOLT_NO_LEGACY_NAMESPACES says: declare only molt::ota /
// molt::remote_log / molt::reset_reason, no global short names.
#define MOLT_NO_LEGACY_NAMESPACES

#include "molt/ota_progress.hpp"
#include "molt/ota_version.hpp"
#include "molt/remote_log.hpp"
#include "molt/reset_reason.hpp"

#include "test_support.hpp"

#include <string>

// The consumer's own short namespaces. Same member names as Molt's old ones,
// different meaning: merging these with Molt's old global declarations would
// be a redefinition, which is exactly the collision this test guards.
namespace ota {
struct Progress {
  int consumer_field;
};
inline int compare_versions(const std::string& a, const std::string& b) {
  (void)a;
  (void)b;
  return 0;
}
}  // namespace ota

namespace remote_log {
inline bool install(int) { return false; }
}  // namespace remote_log

namespace reset_reason {
inline const char* name() { return "consumer"; }
}  // namespace reset_reason

HOST_TEST(molt_namespaces_live_beside_a_consumer_ota) {
  // Molt's own machinery, under its new names.
  EXPECT_TRUE(molt::ota::is_newer("2.0.0", "1.9.9"));
  EXPECT_TRUE(!molt::ota::is_newer("1.9.9", "2.0.0"));
  const molt::ota::Progress progress{molt::ota::Phase::Receiving, 50, "2.0.0",
                                     ""};
  EXPECT_EQ(progress.percent, 50);

  // The consumer's own short names are untouched by Molt's headers.
  const ota::Progress own{7};
  EXPECT_EQ(own.consumer_field, 7);
  EXPECT_EQ(ota::compare_versions("a", "b"), 0);
  EXPECT_TRUE(!remote_log::install(0));
  EXPECT_TRUE(std::string(reset_reason::name()) == "consumer");

  // The ring store type travels with the new remote_log name.
  static molt::remote_log::PersistentStore<64> store;
  (void)store;
}
