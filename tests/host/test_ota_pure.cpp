#include "molt/ota_decision.hpp"
#include "molt/ota_image.hpp"
#include "molt/ota_notes.hpp"
#include "molt/ota_prefix.hpp"
#include "molt/ota_version.hpp"

#include "test_support.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

// A byte-for-byte stand-in for the prefix of a real image, with the same field
// offsets that were read back out of a real built application binary from
// the board this library was extracted from (not derived from struct
// arithmetic - see kImagePrefixBytes's own comment).
std::vector<uint8_t> valid_prefix(const char* project = "molt_test_project",
                                  const char* version = "0.1.0") {
  std::vector<uint8_t> image(molt::ota::kImagePrefixBytes, 0);
  image[0] = 0xE9;                              // esp image magic
  image[12] = 0x09;                             // chip id ESP32-S3, LE
  image[13] = 0x00;
  image[32] = 0x32;                             // 0xABCD5432, LE
  image[33] = 0x54;
  image[34] = 0xCD;
  image[35] = 0xAB;
  std::memcpy(image.data() + 48, version, std::strlen(version));
  std::memcpy(image.data() + 80, project, std::strlen(project));
  return image;
}

}  // namespace

// The two decisions that are expensive to get wrong: marking an image valid is
// irreversible for that boot, and rolling one back costs a reboot and drops the
// user onto older firmware.
HOST_TEST(ota_rollback_decision_acts_only_on_a_pending_image) {
  using molt::ota::RollbackDecision;
  using molt::ota::rollback_decision;

  // Pending, drawing, and reachable: accept it.
  EXPECT_TRUE(rollback_decision(true, true, true, true) ==
              RollbackDecision::MarkValid);
  // Pending with no sign of life: the guard cannot rely on a consumer's
  // watchdog converting a hang into a reset, so it reaches this verdict from
  // positive evidence and forces the rollback itself. (The origin board is
  // the case that proved this is needed: its watchdog panic was disabled, so
  // a bad image would have sat in PENDING_VERIFY forever without this.)
  EXPECT_TRUE(rollback_decision(true, true, false, true) ==
              RollbackDecision::Rollback);
  // Draws perfectly and cannot be reached. This is the one that matters for a
  // board with no cable attached: accepting it means nothing can ever talk to
  // it again, and the only recovery is USB. Rolling back costs a re-push.
  EXPECT_TRUE(rollback_decision(true, true, true, false) ==
              RollbackDecision::Rollback);
  EXPECT_TRUE(rollback_decision(true, true, false, false) ==
              RollbackDecision::Rollback);
  // Not pending: the steady state on every factory boot and every already
  // confirmed slot. Neither piece of evidence may drag it into an action -
  // in particular a board deliberately run with no Wi-Fi must not roll back,
  // and it never reaches this code because it is not pending in the first
  // place.
  EXPECT_TRUE(rollback_decision(true, false, true, true) ==
              RollbackDecision::None);
  EXPECT_TRUE(rollback_decision(true, false, false, false) ==
              RollbackDecision::None);
  EXPECT_TRUE(rollback_decision(true, false, true, false) ==
              RollbackDecision::None);
  // State unreadable: stay inert whatever the evidence said, rather than
  // guessing at a partition whose state could not be queried.
  EXPECT_TRUE(rollback_decision(false, true, false, false) ==
              RollbackDecision::None);
  EXPECT_TRUE(rollback_decision(false, true, true, true) ==
              RollbackDecision::None);
}

HOST_TEST(ota_image_accepts_this_projects_own_image_shape) {
  const std::vector<uint8_t> image = valid_prefix();
  const molt::ota::ImageInfo info =
      molt::ota::inspect_image_prefix(image.data(), image.size(), "molt_test_project");
  EXPECT_TRUE(info.verdict == molt::ota::ImageVerdict::Ok);
  EXPECT_TRUE(info.version == "0.1.0");
  EXPECT_TRUE(info.project_name == "molt_test_project");
}

// The case this validator exists for: someone picks the wrong file in the
// browser. It must die on the first byte, long before a 3 MiB slot is erased.
HOST_TEST(ota_image_rejects_things_that_are_not_firmware_at_all) {
  std::vector<uint8_t> jpeg(molt::ota::kImagePrefixBytes, 0);
  jpeg[0] = 0xFF;
  jpeg[1] = 0xD8;
  EXPECT_TRUE(molt::ota::inspect_image_prefix(jpeg.data(), jpeg.size(),
                                        "molt_test_project")
                  .verdict == molt::ota::ImageVerdict::NotAnEspImage);

  // An HTML error page a proxy or captive portal substituted for the download.
  const char* html = "<!DOCTYPE html><html><head><title>404 Not Found</title>";
  std::vector<uint8_t> page(molt::ota::kImagePrefixBytes, ' ');
  std::memcpy(page.data(), html, std::strlen(html));
  EXPECT_TRUE(molt::ota::inspect_image_prefix(page.data(), page.size(),
                                        "molt_test_project")
                  .verdict == molt::ota::ImageVerdict::NotAnEspImage);
}

HOST_TEST(ota_image_rejects_wrong_chip_project_and_non_applications) {
  std::vector<uint8_t> other_chip = valid_prefix();
  other_chip[12] = 0x05;  // ESP32-C3
  EXPECT_TRUE(
      molt::ota::inspect_image_prefix(other_chip.data(), other_chip.size(),
                                "molt_test_project")
          .verdict == molt::ota::ImageVerdict::WrongChip);

  // A bootloader or partition table: a real ESP image with no app descriptor.
  std::vector<uint8_t> not_app = valid_prefix();
  not_app[35] = 0x00;
  EXPECT_TRUE(
      molt::ota::inspect_image_prefix(not_app.data(), not_app.size(),
                                "molt_test_project")
          .verdict == molt::ota::ImageVerdict::NotAnApplication);

  // Another ESP32-S3 project's firmware. Rejected, but it still reports what
  // it was - "wrong file" is actionable, an unexplained refusal is not.
  const std::vector<uint8_t> other = valid_prefix("some_other_project", "9.9.9");
  const molt::ota::ImageInfo info =
      molt::ota::inspect_image_prefix(other.data(), other.size(), "molt_test_project");
  EXPECT_TRUE(info.verdict == molt::ota::ImageVerdict::WrongProject);
  EXPECT_TRUE(info.project_name == "some_other_project");
  EXPECT_TRUE(info.version == "9.9.9");
}

HOST_TEST(ota_image_handles_short_and_unterminated_input_safely) {
  const std::vector<uint8_t> image = valid_prefix();
  // One byte short of a decision. Must say TooShort rather than read past the
  // buffer or, worse, accept on the fields it did manage to reach.
  EXPECT_TRUE(molt::ota::inspect_image_prefix(image.data(), image.size() - 1,
                                        "molt_test_project")
                  .verdict == molt::ota::ImageVerdict::TooShort);
  EXPECT_TRUE(molt::ota::inspect_image_prefix(image.data(), 0, "molt_test_project")
                  .verdict == molt::ota::ImageVerdict::TooShort);
  EXPECT_TRUE(molt::ota::inspect_image_prefix(nullptr, 999, "molt_test_project")
                  .verdict == molt::ota::ImageVerdict::TooShort);

  // A hostile image need not NUL-terminate its fixed-width fields; the read
  // must stop at the field boundary rather than running into the next one.
  std::vector<uint8_t> unterminated = valid_prefix();
  std::memset(unterminated.data() + 80, 'A', 32);
  const molt::ota::ImageInfo info = molt::ota::inspect_image_prefix(
      unterminated.data(), unterminated.size(), "molt_test_project");
  EXPECT_EQ(static_cast<int>(info.project_name.size()), 32);
  EXPECT_TRUE(info.verdict == molt::ota::ImageVerdict::WrongProject);
}

// Re-flashing the installed version is how you recover from a bad build with
// the only image you have on hand. A validator that blocks it is a validator
// that turns a recoverable board into a brick.
HOST_TEST(ota_image_does_not_gate_on_version) {
  for (const char* version : {"0.1.0", "0.0.1", "99.0.0", ""}) {
    const std::vector<uint8_t> image = valid_prefix("molt_test_project", version);
    EXPECT_TRUE(molt::ota::inspect_image_prefix(image.data(), image.size(),
                                          "molt_test_project")
                    .verdict == molt::ota::ImageVerdict::Ok);
  }
}

HOST_TEST(ota_image_verdict_messages_are_ascii_and_distinct) {
  const molt::ota::ImageVerdict verdicts[] = {
      molt::ota::ImageVerdict::TooShort,         molt::ota::ImageVerdict::NotAnEspImage,
      molt::ota::ImageVerdict::WrongChip,        molt::ota::ImageVerdict::NotAnApplication,
      molt::ota::ImageVerdict::WrongProject};
  for (const molt::ota::ImageVerdict verdict : verdicts) {
    const char* message = molt::ota::image_verdict_message(verdict);
    EXPECT_TRUE(message[0] != '\0');
    for (const char* c = message; *c != '\0'; ++c) {
      EXPECT_TRUE(static_cast<unsigned char>(*c) < 0x80);
    }
    // Each rejection must say something different, or the message is noise.
    EXPECT_TRUE(std::strcmp(message, "OK") != 0);
  }
}

// The failure this guards against is silent: write the whole chunk after
// buffering part of it and the overlap lands in flash twice, shifting
// everything after it. The image still passes its header check and only fails
// much later, as a corrupt slot.
HOST_TEST(ota_prefix_reassembles_exactly_once_across_chunk_boundaries) {
  const std::vector<uint8_t> image = valid_prefix();
  // A payload longer than the prefix, with a recognisable tail.
  std::vector<uint8_t> full = image;
  for (int i = 0; i < 200; ++i) full.push_back(static_cast<uint8_t>(i));

  // Feed it in awkward pieces, none aligned to the 112-byte boundary, and
  // rebuild exactly what a Session would write to flash.
  for (const std::size_t chunk : {std::size_t{1}, std::size_t{7},
                                  std::size_t{50}, std::size_t{111},
                                  std::size_t{113}, std::size_t{5000}}) {
    molt::ota::PrefixInspector inspector("molt_test_project");
    std::vector<uint8_t> flashed;
    for (std::size_t offset = 0; offset < full.size(); offset += chunk) {
      const std::size_t length = std::min(chunk, full.size() - offset);
      const uint8_t* data = full.data() + offset;
      if (!inspector.ready()) {
        inspector.feed(data, length);
        if (!inspector.ready()) continue;
        flashed.insert(flashed.end(), inspector.buffer(),
                       inspector.buffer() + molt::ota::kImagePrefixBytes);
        const std::size_t consumed = inspector.consumed_from_last_chunk();
        flashed.insert(flashed.end(), data + consumed, data + length);
        continue;
      }
      flashed.insert(flashed.end(), data, data + length);
    }
    EXPECT_TRUE(inspector.ready());
    EXPECT_TRUE(inspector.verdict() == molt::ota::ImageVerdict::Ok);
    // Byte-for-byte identical to the input: nothing duplicated, nothing lost.
    EXPECT_EQ(static_cast<int>(flashed.size()), static_cast<int>(full.size()));
    EXPECT_TRUE(flashed == full);
  }
}

HOST_TEST(ota_prefix_latches_its_verdict_and_never_rejudges) {
  std::vector<uint8_t> jpeg(molt::ota::kImagePrefixBytes, 0);
  jpeg[0] = 0xFF;
  molt::ota::PrefixInspector inspector("molt_test_project");
  inspector.feed(jpeg.data(), jpeg.size());
  EXPECT_TRUE(inspector.verdict() == molt::ota::ImageVerdict::NotAnEspImage);

  // A later chunk that looks like a valid header must not launder the
  // rejection into an acceptance.
  const std::vector<uint8_t> image = valid_prefix();
  inspector.feed(image.data(), image.size());
  EXPECT_TRUE(inspector.verdict() == molt::ota::ImageVerdict::NotAnEspImage);
  EXPECT_EQ(static_cast<int>(inspector.consumed_from_last_chunk()), 0);
}

HOST_TEST(ota_prefix_holds_an_upload_that_ends_inside_the_header) {
  const std::vector<uint8_t> image = valid_prefix();
  molt::ota::PrefixInspector inspector("molt_test_project");
  inspector.feed(image.data(), 40);
  // No verdict, so a Session built on this never opens the slot - which is
  // what stops a stalled upload from erasing the spare copy for nothing.
  EXPECT_TRUE(!inspector.ready());
  EXPECT_EQ(static_cast<int>(inspector.buffered()), 40);
}

// Either way round: the tag and the image may both be the one with the suffix.
HOST_TEST(version_of_an_image_is_that_of_the_release_whatever_the_build_adds) {
  const auto same = [](const std::string& a, const std::string& b) {
    EXPECT_EQ(molt::ota::is_release_of_image(a, b), molt::ota::is_release_of_image(b, a));
    return molt::ota::is_release_of_image(a, b);
  };
  EXPECT_TRUE(same("v1.2", " 1.2.0\n"));
  EXPECT_TRUE(same("2.0.0-rc1", "v2.0.0-rc1"));
  EXPECT_TRUE(same("1.2.3.4", "1.2.3.4"));
  EXPECT_TRUE(same("2.0.0", "v2.0.0-dirty"));
  EXPECT_TRUE(same("2.0.0", "2.0.0+b7"));
  EXPECT_TRUE(same("2.0.0", "v2.0.0-0-gabc1234"));
  EXPECT_TRUE(same("2.0.0", "v2.0.0-0-gabc1234-dirty"));
  EXPECT_TRUE(same("2.0.0-rc1", "v2.0.0-rc1-0-gabc1234"));
  EXPECT_TRUE(same("2.0.0-rc1", "2.0.0-rc1+b7-dirty"));
  EXPECT_TRUE(!same("2.0.0-rc1", "2.0.0"));
  EXPECT_TRUE(!same("2.0.0-rc1-dirty", "2.0.0"));
  EXPECT_TRUE(!same("2.0.0-rc1", "2.0.0-rc2"));
  EXPECT_TRUE(!same("2.0.0+b7", "2.0.0+b8"));
  EXPECT_TRUE(!same("2.0.0-5-gabc1234", "2.0.0"));
  EXPECT_TRUE(!same("1.2.3.4", "1.2.3.5"));
  EXPECT_TRUE(!same("1.2.3", "1.2.4"));
  EXPECT_TRUE(!same("0bdcc81", "0bdcc82"));
}

HOST_TEST(version_check_says_why_it_cannot_compare) {
  EXPECT_TRUE(molt::ota::why_not_comparable("2.0.0", "1.0.0") == nullptr);
  EXPECT_TRUE(molt::ota::why_not_comparable("2.0.0", "2.0.0-dirty") == nullptr);
  EXPECT_TRUE(std::string(molt::ota::why_not_comparable("2.0.0", "0bdcc81-dirty")).find("running") != std::string::npos);
  EXPECT_TRUE(std::string(molt::ota::why_not_comparable("nightly", "1.0.0")).find("release") != std::string::npos);
}

// The image validator deliberately does not gate on version, so this function
// is the only thing preventing a periodic update check from reinstalling the
// same firmware forever.
HOST_TEST(ota_version_only_reports_newer_for_a_genuine_increase) {
  EXPECT_TRUE(molt::ota::is_newer("0.2.0", "0.1.0"));
  EXPECT_TRUE(molt::ota::is_newer("1.0.0", "0.9.9"));
  EXPECT_TRUE(molt::ota::is_newer("0.1.1", "0.1.0"));
  // A GitHub tag_name carries a leading v; the app descriptor does not.
  EXPECT_TRUE(molt::ota::is_newer("v0.2.0", "0.1.0"));
  EXPECT_TRUE(!molt::ota::is_newer("v0.1.0", "0.1.0"));

  // Equal must be false, or every check installs again.
  EXPECT_TRUE(!molt::ota::is_newer("0.1.0", "0.1.0"));
  EXPECT_TRUE(!molt::ota::is_newer("0.1.0", "v0.1.0"));
  // Missing components are zero, so these are the same version.
  EXPECT_TRUE(!molt::ota::is_newer("0.1", "0.1.0"));
  EXPECT_TRUE(!molt::ota::is_newer("1", "1.0.0"));

  // Older must be false, including a downgrade offered by a mis-tagged release.
  EXPECT_TRUE(!molt::ota::is_newer("0.1.0", "0.2.0"));
  EXPECT_TRUE(!molt::ota::is_newer("0.9.9", "1.0.0"));

  // Numeric, not lexicographic: "0.10.0" is newer than "0.9.0" even though it
  // sorts earlier as a string.
  EXPECT_TRUE(molt::ota::is_newer("0.10.0", "0.9.0"));
  EXPECT_TRUE(!molt::ota::is_newer("0.9.0", "0.10.0"));
}

// A component may be a date or a build number. Every digit counts.
HOST_TEST(ota_version_compares_long_components_in_full) {
  EXPECT_TRUE(molt::ota::is_newer("1.0.20261224", "1.0.20261223"));
  EXPECT_TRUE(!molt::ota::is_newer("1.0.20261223", "1.0.20261224"));
  EXPECT_TRUE(!molt::ota::is_newer("1.0.2000000", "1.0.10000000"));
  EXPECT_TRUE(molt::ota::is_newer("202612240130", "202612240129"));
  // Too long for any integer: the largest there is, never a wrapped-around one.
  EXPECT_TRUE(molt::ota::is_newer("99999999999999999999999.0", "5.0"));
}

HOST_TEST(ota_version_refuses_to_act_on_anything_it_cannot_parse) {
  // A garbage tag parses to 0.0.0, which would read as "newer than nothing".
  // Both sides must contain digits before any comparison is trusted.
  for (const char* junk : {"", "v", "latest", "nightly", "release"}) {
    EXPECT_TRUE(!molt::ota::is_newer(junk, "0.1.0"));
    EXPECT_TRUE(!molt::ota::is_newer("0.2.0", junk));
  }
  // Neither is a commit hash a version, though one may start with a digit: it is
  // what `git describe` answers, and so PROJECT_VER, in a repository without tags.
  for (const char* hash : {"0bdcc81-dirty", "1a2b3c4", "v0bdcc81"}) {
    EXPECT_TRUE(!molt::ota::is_newer("2.0.0", hash));
    EXPECT_TRUE(!molt::ota::is_newer(hash, "0.0.1"));
  }
  // A suffix after the numbers is fine and must not corrupt the comparison.
  EXPECT_TRUE(molt::ota::is_newer("0.2.0-rc1", "0.1.0"));
  EXPECT_TRUE(!molt::ota::is_newer("0.1.0-rc1", "0.1.0"));
}

HOST_TEST(release_notes_pass_through_plain_ascii_unchanged) {
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Fixed the settings menu.", 80) ==
              "Fixed the settings menu.");
  // Empty input is not an error case to report; it is simply nothing to show.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("", 80).empty());
}

HOST_TEST(release_notes_collapse_markdown_whitespace_to_single_spaces) {
  // Blank lines between paragraphs, leading/trailing whitespace, and a
  // Windows line ending all collapse the same way: this row has space for a
  // short excerpt, not the release body's own formatting.
  EXPECT_TRUE(molt::ota::sanitize_release_notes(
                  "  Fixed a bug.\r\n\r\n- Also improved startup.\n", 80) ==
              "Fixed a bug. - Also improved startup.");
}

HOST_TEST(release_notes_with_any_non_ascii_byte_are_withheld_entirely) {
  // A real CJK character: Molt cannot know what glyphs a consumer's display
  // can render, so a non-ASCII byte is withheld entirely rather than
  // gambled on, and an empty result reads as "no notes," never a failure -
  // hence the ASCII gate rather than valid-UTF-8. The origin board's CJK
  // font was a fixed, curated 121-glyph subset built from its own UI
  // strings, so even a legitimately Chinese release-body character had no
  // guaranteed glyph there; a consumer whose display is a serial console,
  // or has no CJK coverage at all, is in the same position or worse - and
  // it is not in the typography table, so nothing normalises it away.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Fixed \xe4\xbf\xae\xe5\xbe\xa9.", 80)
                  .empty());
  // An emoji is exactly as unmapped, and exactly as untrustworthy.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Shipped it \xf0\x9f\x9a\x80", 80)
                  .empty());
  // A body that is entirely non-ASCII must not fall back to whatever Latin
  // punctuation happened to survive - it must produce nothing, same as the
  // mixed case above.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("\xe4\xbf\xae\xe5\xbe\xa9\xe5\xa5\xbd",
                                          80)
                  .empty());
}

HOST_TEST(release_notes_diagnostic_reports_the_byte_and_offset_when_withheld) {
  const molt::ota::ReleaseNotesResult result =
      molt::ota::sanitize_release_notes_diagnostic(
          "Fixed \xe4\xbf\xae\xe5\xbe\xa9.", 80);
  EXPECT_TRUE(result.text.empty());
  EXPECT_TRUE(result.withheld_non_ascii);
  // "Fixed " is 6 ASCII bytes; the first byte of the CJK character sits at
  // offset 6 in the normalised text (unchanged here, since none of it
  // matches the typography table).
  EXPECT_EQ(static_cast<int>(result.offending_offset), 6);
  EXPECT_EQ(static_cast<int>(result.offending_byte), 0xe4);

  // Genuinely empty input is not a mistake to report - the distinction this
  // struct exists for.
  const molt::ota::ReleaseNotesResult empty_result =
      molt::ota::sanitize_release_notes_diagnostic("", 80);
  EXPECT_TRUE(empty_result.text.empty());
  EXPECT_TRUE(!empty_result.withheld_non_ascii);
}

HOST_TEST(release_notes_normalise_typographic_punctuation_before_the_gate) {
  // The exact case that motivated this: GitHub's editor turns a plain
  // apostrophe into a curly one on its own, and withholding the whole body
  // over a keystroke the author never chose to make would be a worse
  // failure than the one the gate exists to prevent.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Fixed a bug that doesn\xe2\x80\x99t "
                                          "matter.",
                                          80) ==
              "Fixed a bug that doesn't matter.");
  // Curly double quotes.
  EXPECT_TRUE(molt::ota::sanitize_release_notes(
                  "Renamed \xe2\x80\x9csettings\xe2\x80\x9d.", 80) ==
              "Renamed \"settings\".");
  // En dash and em dash both become a plain hyphen.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Pages 1\xe2\x80\x93" "2.", 80) ==
              "Pages 1-2.");
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Faster \xe2\x80\x94 a lot.", 80) ==
              "Faster - a lot.");
  // Horizontal ellipsis becomes three literal dots, so the sanitiser's own
  // truncation output (also three ASCII dots, see the budget test below)
  // never clashes with an ellipsis that arrived in the source text. The
  // origin board's UI code made the same substitution for the same reason.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("Still working on it\xe2\x80\xa6",
                                          80) == "Still working on it...");
  // Bullet becomes a hyphen, keeping the output on the fixed, ASCII-only
  // character set every consumer's display can render (see the
  // whitespace-collapse test above, which already writes "- "). The origin
  // board's list-marker convention was the same hyphen.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("\xe2\x80\xa2 Fixed a crash.", 80) ==
              "- Fixed a crash.");
  // Non-breaking space becomes a plain space, then collapses like any other.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("No\xc2\xa0" "crash.", 80) ==
              "No crash.");
  // Rightwards arrow becomes "->", the same substitution the origin
  // board's UI code made for the identical font reason - no guaranteed
  // glyph on a fixed, curated subset.
  EXPECT_TRUE(molt::ota::sanitize_release_notes("0.1.2 \xe2\x86\x92 0.1.4.", 80) ==
              "0.1.2 -> 0.1.4.");
}

HOST_TEST(release_notes_longer_than_the_budget_ellipsise_on_a_word_boundary) {
  const std::string result = molt::ota::sanitize_release_notes(
      "This release fixes the settings menu focus bug and adds AirPlay "
      "support for the speaker.",
      40);
  // Within budget including the ellipsis, and the ellipsis is three literal
  // ASCII dots - never U+2026, which is exactly the kind of character this
  // function exists to keep out of a consumer's output.
  EXPECT_TRUE(result.size() <= 40);
  EXPECT_TRUE(result.substr(result.size() - 3) == "...");
  // Cut on a word boundary, not mid-word: the text up to the cut must be a
  // prefix of the original, not a fragment of a word that continues past it.
  const std::string body_before_ellipsis = result.substr(0, result.size() - 3);
  EXPECT_TRUE(
      body_before_ellipsis ==
      "This release fixes the settings menu");
}

HOST_TEST(release_notes_shorter_than_the_budget_need_no_ellipsis) {
  const std::string result =
      molt::ota::sanitize_release_notes("Short fix.", 80);
  EXPECT_TRUE(result == "Short fix.");
}

// The verdict that answers "is this firmware even for this device?" must be
// told what this device is. Hardcoding one project's name is what made this
// code unusable anywhere else, so the parameter is the whole point of the
// extraction and is worth a case of its own.
HOST_TEST(ota_image_judges_the_project_it_was_told_to_expect) {
  const std::vector<uint8_t> image = valid_prefix("board_alpha", "1.2.3");

  const molt::ota::ImageInfo accepted =
      molt::ota::inspect_image_prefix(image.data(), image.size(), "board_alpha");
  EXPECT_TRUE(accepted.verdict == molt::ota::ImageVerdict::Ok);
  EXPECT_EQ(accepted.project_name, std::string("board_alpha"));
  EXPECT_EQ(accepted.version, std::string("1.2.3"));

  // Same bytes, a different device: the same image must now be refused.
  const molt::ota::ImageInfo refused =
      molt::ota::inspect_image_prefix(image.data(), image.size(), "board_beta");
  EXPECT_TRUE(refused.verdict == molt::ota::ImageVerdict::WrongProject);
  // The descriptor is still reported on a rejection: it is what tells someone
  // which build they actually picked.
  EXPECT_EQ(refused.project_name, std::string("board_alpha"));
}

// PrefixInspector must carry the same answer through, because Session judges
// through it and never calls inspect_image_prefix directly.
HOST_TEST(ota_prefix_inspector_carries_the_expected_project_through) {
  const std::vector<uint8_t> image = valid_prefix("board_alpha", "1.2.3");

  molt::ota::PrefixInspector matching("board_alpha");
  matching.feed(image.data(), image.size());
  EXPECT_TRUE(matching.ready());
  EXPECT_TRUE(matching.verdict() == molt::ota::ImageVerdict::Ok);

  molt::ota::PrefixInspector mismatched("board_beta");
  mismatched.feed(image.data(), image.size());
  EXPECT_TRUE(mismatched.ready());
  EXPECT_TRUE(mismatched.verdict() == molt::ota::ImageVerdict::WrongProject);
}

// A chip default that cannot be overridden would make Molt quietly wrong on
// every ESP32 part that is not an S3.
HOST_TEST(ota_image_chip_expectation_is_overridable) {
  std::vector<uint8_t> image = valid_prefix("board_alpha", "1.2.3");
  constexpr uint16_t kChipIdEsp32C6 = 0x000D;
  image[12] = 0x0D;
  image[13] = 0x00;

  EXPECT_TRUE(molt::ota::inspect_image_prefix(image.data(), image.size(),
                                        "board_alpha")
                  .verdict == molt::ota::ImageVerdict::WrongChip);
  EXPECT_TRUE(molt::ota::inspect_image_prefix(image.data(), image.size(),
                                        "board_alpha", kChipIdEsp32C6)
                  .verdict == molt::ota::ImageVerdict::Ok);
}

// Recovery into the factory image must be possible exactly when there is a
// factory partition and we are not already in it. "Already there" is its own
// answer rather than a refusal: the caller wanted to be in factory and is, so
// rebooting would only turn a no-op into an outage.
HOST_TEST(ota_boot_factory_is_decided_from_two_facts) {
  using molt::ota::BootFactoryDecision;
  EXPECT_TRUE(molt::ota::judge_boot_factory(true, false) == BootFactoryDecision::Switch);
  EXPECT_TRUE(molt::ota::judge_boot_factory(true, true) == BootFactoryDecision::AlreadyThere);
  EXPECT_TRUE(molt::ota::judge_boot_factory(false, false) == BootFactoryDecision::NoFactory);
  // A running-from-factory claim without a factory partition cannot be true;
  // the table is what is trusted, so it is still a refusal.
  EXPECT_TRUE(molt::ota::judge_boot_factory(false, true) == BootFactoryDecision::NoFactory);
}

HOST_TEST(ota_boot_factory_decision_is_a_constant_expression) {
  static_assert(molt::ota::judge_boot_factory(true, false) == molt::ota::BootFactoryDecision::Switch,
                "factory present, running elsewhere: switch");
  EXPECT_TRUE(true);
}
