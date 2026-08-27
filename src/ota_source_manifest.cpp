#include "molt/ota_source.hpp"

#include <cJSON.h>

#include <cstring>

#include "molt/ota_notes.hpp"
#include "molt/ota_version.hpp"

#ifndef MOLT_HOST_BUILD
#include <esp_app_desc.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>

#include "molt/ota_http.hpp"
#endif

namespace ota {
namespace {

#ifndef MOLT_HOST_BUILD
constexpr char kTag[] = "ota";

// A manifest is four short strings. Anything much larger is not one, and
// reading it into a fixed buffer means a hostile or broken host cannot make
// this allocate without bound.
constexpr std::size_t kMaxManifestBytes = 1024;
// 15s, matching ota_pull and ota_source_github.
//
// It was 8s, on the reasoning that a manifest is four short strings. That
// measures the wrong thing: the body is tiny but the TLS handshake in front of
// it is identical to the download's, and the handshake is what takes the time.
// Against a host reached through a relay -- a Tailscale Funnel, in the case
// that found this -- that handshake measured 5s to 9s, so the shortest of
// molt's three timeouts was sitting on top of the distribution and failing
// roughly half the time with "Could not reach the firmware host".
//
// A check that has to be retried is worse than a check that waits: the user
// reads the first answer.
constexpr int kTimeoutMs = 15'000;
#endif

const char* string_field(const cJSON* object, const char* name) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
  return cJSON_IsString(item) && item->valuestring != nullptr
             ? item->valuestring
             : nullptr;
}

}  // namespace

bool parse_manifest(const char* json, const char* running_version,
                    ReleaseInfo& out) {
  out = ReleaseInfo{};
  if (json == nullptr || *json == '\0') return false;

  cJSON* root = cJSON_Parse(json);
  if (root == nullptr) return false;
  struct Deleter {
    cJSON* root;
    ~Deleter() { cJSON_Delete(root); }
  } deleter{root};

  if (!cJSON_IsObject(root)) return false;

  const char* version = string_field(root, "version");
  const char* url = string_field(root, "url");
  // Both are required. A version with no url cannot be installed; a url with
  // no version cannot be compared, and installing without comparing is what
  // is_newer exists to prevent.
  if (version == nullptr || url == nullptr) return false;
  // Refused here rather than at the download, so it is visible at the moment
  // someone is deciding rather than after they have committed.
  if (std::strncmp(url, "https://", 8) != 0) return false;

  out.version = version;
  out.firmware_url = url;
  // Anything unparseable on either side answers false -- see ota_version.hpp.
  // A device that has never had PROJECT_VER set is in exactly that state, so
  // this abstains rather than reinstalling forever.
  out.update_available =
      is_newer(out.version, running_version != nullptr ? running_version : "");

  const char* notes = string_field(root, "notes");
  if (notes != nullptr) out.notes = sanitize_release_notes(notes, kMaxNotesChars);

  out.ok = true;
  return true;
}

#ifndef MOLT_HOST_BUILD
ReleaseInfo check_http_manifest(const char* url) {
  ReleaseInfo info;
  if (url == nullptr || *url == '\0') {
    info.message = "No firmware manifest configured";
    return info;
  }

  esp_http_client_config_t config = {};
  config.url = url;
  config.method = HTTP_METHOD_GET;
  config.timeout_ms = kTimeoutMs;
  // Never disable this. Without it, an impersonator -- not an eavesdropper --
  // receives the header the hook attaches, the only credential this endpoint
  // has.
  config.crt_bundle_attach = esp_crt_bundle_attach;

  esp_http_client_handle_t client = esp_http_client_init(&config);
  if (client == nullptr) {
    info.message = "Could not start the update check";
    return info;
  }
  struct Closer {
    esp_http_client_handle_t client;
    ~Closer() {
      esp_http_client_close(client);
      esp_http_client_cleanup(client);
    }
  } closer{client};

  apply_request_headers(client);

  // Follows redirects itself for the same reason pull_from_url does: a 301
  // or 302 in front of the manifest -- a bucket, a CDN, trailing-slash
  // normalisation, a moved host -- would otherwise arrive as the response
  // body instead of being followed. See open_following_redirects.
  const int status = open_following_redirects(client, url);
  if (status < 0) {
    info.message = "Could not reach the firmware host";
    return info;
  }
  if (status != 200) {
    ESP_LOGE(kTag, "manifest host answered HTTP %d", status);
    info.message = status == 401 || status == 403
                       ? "Firmware host rejected the credential"
                       : "Firmware host returned an error";
    return info;
  }

  // One byte of headroom for the terminator, so a body of exactly the cap
  // still parses.
  char body[kMaxManifestBytes + 1];
  const int read = esp_http_client_read_response(client, body, kMaxManifestBytes);
  if (read <= 0) {
    info.message = "Firmware host sent an empty manifest";
    return info;
  }
  body[read] = '\0';

  const esp_app_desc_t* desc = esp_app_get_description();
  if (!parse_manifest(body, desc != nullptr ? desc->version : "", info)) {
    ESP_LOGE(kTag, "manifest did not parse (%d bytes)", read);
    info.message = "Firmware host sent an unusable manifest";
    return info;
  }
  ESP_LOGI(kTag, "manifest: version=%s update=%s", info.version.c_str(),
           info.update_available ? "available" : "none");
  info.message = info.update_available ? "Update available" : "Up to date";
  return info;
}
#endif

}  // namespace ota
