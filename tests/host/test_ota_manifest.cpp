#include "molt/ota_source.hpp"

#include "test_support.hpp"

// The manifest is the one part of the HTTP source with logic in it. Everything
// else is esp_http_client, which cannot be tested here and is covered by the
// smoke build instead.
HOST_TEST(ota_manifest_reports_an_update_only_for_a_genuinely_newer_version) {
  const char* json =
      R"({"version":"0.2.0","url":"https://h.example/firmware","notes":"Fixes"})";

  molt::ota::ReleaseInfo newer;
  EXPECT_TRUE(molt::ota::parse_manifest(json, "0.1.0", newer));
  EXPECT_TRUE(newer.ok);
  EXPECT_TRUE(newer.update_available);
  EXPECT_EQ(newer.version, std::string("0.2.0"));
  EXPECT_EQ(newer.firmware_url, std::string("https://h.example/firmware"));
  EXPECT_EQ(newer.notes, std::string("Fixes"));

  // Parsed fine, nothing to install. `ok` is about the request, not the answer.
  molt::ota::ReleaseInfo same;
  EXPECT_TRUE(molt::ota::parse_manifest(json, "0.2.0", same));
  EXPECT_TRUE(same.ok);
  EXPECT_TRUE(!same.update_available);

  molt::ota::ReleaseInfo older;
  EXPECT_TRUE(molt::ota::parse_manifest(json, "0.3.0", older));
  EXPECT_TRUE(older.ok);
  EXPECT_TRUE(!older.update_available);
}

// An unparseable running version must never read as "anything is newer": that
// is a device that reinstalls firmware forever. A build with no PROJECT_VER
// set yet ships in exactly this state, so it is not hypothetical.
HOST_TEST(ota_manifest_refuses_to_compare_against_an_unparseable_version) {
  const char* json = R"({"version":"0.2.0","url":"https://h.example/f"})";

  molt::ota::ReleaseInfo info;
  // Starts with a 0: read as a number it would be older than anything.
  EXPECT_TRUE(molt::ota::parse_manifest(json, "0bdcc81-dirty", info));
  EXPECT_TRUE(info.ok);
  EXPECT_TRUE(!info.update_available);
  // The version still comes through, so a person reading a log or a serial
  // console can see what is on offer even when the comparison abstained.
  EXPECT_EQ(info.version, std::string("0.2.0"));
}

// check_http_manifest() caps how much of the response body it reads into its
// fixed buffer (see kMaxManifestBytes in src/ota_source_manifest.cpp); that
// truncation itself happens over a real esp_http_client stream and is not
// host-testable. Its consequence is, though: parse_manifest() fed a body cut
// off mid-object -- exactly what a truncated read hands it -- must fail to
// parse rather than partially accept it.
HOST_TEST(ota_manifest_rejects_a_body_truncated_mid_object) {
  molt::ota::ReleaseInfo info;
  EXPECT_TRUE(!molt::ota::parse_manifest(
      R"({"version":"0.2.0","url":"https://h.example/firm)", "0.1.0", info));
}

HOST_TEST(ota_manifest_rejects_bodies_it_cannot_act_on) {
  molt::ota::ReleaseInfo info;

  EXPECT_TRUE(!molt::ota::parse_manifest("", "0.1.0", info));
  EXPECT_TRUE(!molt::ota::parse_manifest("{", "0.1.0", info));
  EXPECT_TRUE(!molt::ota::parse_manifest("[]", "0.1.0", info));
  // A version with no URL cannot be installed, so it is not a usable answer.
  EXPECT_TRUE(!molt::ota::parse_manifest(R"({"version":"0.2.0"})", "0.1.0", info));
  // A URL with no version cannot be compared, and installing blind is what
  // is_newer exists to prevent.
  EXPECT_TRUE(!molt::ota::parse_manifest(R"({"url":"https://h.example/f"})", "0.1.0", info));
  // Plaintext must be refused here rather than at the download, so it is
  // visible at the point where someone is deciding.
  EXPECT_TRUE(!molt::ota::parse_manifest(
      R"({"version":"0.2.0","url":"http://h.example/f"})", "0.1.0", info));
  // Wrong types are not the same as missing.
  EXPECT_TRUE(!molt::ota::parse_manifest(
      R"({"version":2,"url":"https://h.example/f"})", "0.1.0", info));
}

HOST_TEST(ota_manifest_notes_are_optional_and_sanitised) {
  molt::ota::ReleaseInfo none;
  EXPECT_TRUE(molt::ota::parse_manifest(
      R"({"version":"0.2.0","url":"https://h.example/f"})", "0.1.0", none));
  EXPECT_TRUE(none.notes.empty());

  // Non-ASCII notes are withheld entirely rather than mangled -- the same rule
  // ota_notes.hpp already applies, reused rather than restated.
  molt::ota::ReleaseInfo unicode;
  EXPECT_TRUE(molt::ota::parse_manifest(
      R"({"version":"0.2.0","url":"https://h.example/f","notes":"café"})",
      "0.1.0", unicode));
  EXPECT_TRUE(unicode.notes.empty());

  molt::ota::ReleaseInfo long_notes;
  const std::string body =
      std::string(R"({"version":"0.2.0","url":"https://h.example/f","notes":")") +
      std::string(200, 'a') + R"("})";
  EXPECT_TRUE(molt::ota::parse_manifest(body.c_str(), "0.1.0", long_notes));
  // 200 identical characters are a single word with no boundary inside the
  // truncation budget, so the cut falls back to a hard cut at budget length
  // (kMaxNotesChars - 3) rather than at a word boundary -- confirmed by
  // observing sanitize_release_notes() directly rather than assumed from the
  // source: it returns (kMaxNotesChars - 3) 'a's followed by "...", not the
  // empty string a too-loose size check would also have accepted.
  EXPECT_TRUE(long_notes.notes.size() == molt::ota::kMaxNotesChars);
  EXPECT_TRUE(long_notes.notes.substr(0, molt::ota::kMaxNotesChars - 3) ==
              std::string(molt::ota::kMaxNotesChars - 3, 'a'));
  EXPECT_TRUE(long_notes.notes.substr(molt::ota::kMaxNotesChars - 3) == "...");
}
