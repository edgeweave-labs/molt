#include "molt/ota_source.hpp"

#include <cJSON.h>

#include <cstring>

#include "molt/ota_notes.hpp"
#include "molt/ota_version.hpp"

#ifndef MOLT_HOST_BUILD
#include <esp_app_desc.h>
#include <esp_http_client.h>
#include <esp_log.h>

#include "molt/ota.hpp"
#include "molt/ota_http.hpp"
#endif

namespace molt::ota {
namespace {

#ifndef MOLT_HOST_BUILD
constexpr char kTag[] = "ota";

// A manifest is a few short strings, plus notes of which only the beginning is
// shown. The limit is there so that a hostile or broken host cannot make this
// allocate without bound.
constexpr std::size_t kMaxManifestBytes = 4096;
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
void withhold_rejected_release(ReleaseInfo& info) {
  if (!info.update_available) return;
  const LastUpdate last = last_update();
  if (!last.rejected || !is_release_of_image(info.version, last.version)) return;
  ESP_LOGW(kTag, "not offering %s: this device tried it (%s) and rejected it",
           info.version.c_str(), last.version.c_str());
  info.update_available = false;
  info.message = "Update " + info.version + " was rejected by this device";
}

ReleaseInfo check_http_manifest(const char* url) {
  ReleaseInfo info;
  if (url == nullptr || *url == '\0') {
    info.message = "No firmware manifest configured";
    return info;
  }

  esp_http_client_config_t config = request_config(url);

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
    info.message = status == kInsecureUrl ? "Firmware manifest URL must be https"
                   : status == kInsecureRedirect
                       ? "Firmware host redirects to an address that is not https"
                       : "Could not reach the firmware host";
    return info;
  }
  if (status != 200) {
    ESP_LOGE(kTag, "manifest host answered HTTP %d", status);
    info.message = status == 401 || status == 403
                       ? "Firmware host rejected the credential"
                       : "Firmware host returned an error";
    return info;
  }

  std::string body;
  const BodyResult read = read_body(client, kMaxManifestBytes, body);
  if (read != BodyResult::Ok) {
    info.message = read == BodyResult::TooLarge ? "Firmware manifest is too large"
                                                : "Update check interrupted";
    return info;
  }
  if (body.empty()) {
    info.message = "Firmware host sent an empty manifest";
    return info;
  }

  const esp_app_desc_t* desc = esp_app_get_description();
  const std::string running = desc != nullptr ? desc->version : "";
  if (!parse_manifest(body.c_str(), running.c_str(), info)) {
    ESP_LOGE(kTag, "manifest did not parse (%u bytes)", static_cast<unsigned>(body.size()));
    info.message = "Firmware host sent an unusable manifest";
    return info;
  }
  ESP_LOGI(kTag, "manifest: running=%s version=%s update=%s", running.c_str(),
           info.version.c_str(), info.update_available ? "available" : "none");
  const char* const incomparable = why_not_comparable(info.version, running);
  info.message = info.update_available     ? "Update available"
                 : incomparable != nullptr ? incomparable
                                           : "Up to date";
  withhold_rejected_release(info);
  return info;
}
#endif

}  // namespace molt::ota
