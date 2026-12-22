#include "fake_http.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <esp_crt_bundle.h>
#include <esp_http_client.h>

namespace {
std::map<std::string, fake::Answer> g_answers;
std::vector<fake::Request> g_requests;

// As esp_http_client_set_url: a user name and password in the URL become the
// client's, and get_url does not show them.
std::string take_userinfo(std::string url, std::string& username) {
  const std::size_t host = url.find("://") + 3;
  const std::size_t at = url.find('@', host);
  if (at == std::string::npos || at > url.find('/', host)) return url;
  username = url.substr(host, url.find(':', host) - host);
  return url.erase(host, at + 1 - host);
}

std::string authority_of(const std::string& url) {
  return url.substr(0, url.find('/', url.find("://") + 3));
}
}  // namespace

struct esp_http_client {
  std::string url;
  std::map<std::string, std::string> headers;
  fake::Answer answer;
  std::size_t read = 0;
  int status = -1;
  std::string cached;  // body bytes read together with the headers
  std::string username;
  esp_http_client_auth_type_t auth = HTTP_AUTH_TYPE_NONE;
  std::size_t tx_bytes = 512;
};

namespace fake {
void web(const std::map<std::string, Answer>& answers) {
  g_answers = answers;
  g_requests.clear();
}
const std::vector<Request>& requests() { return g_requests; }
}  // namespace fake

extern "C" {

esp_err_t esp_crt_bundle_attach(void*) { return ESP_OK; }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config) {
  auto* client = new esp_http_client;
  client->url = take_userinfo(config->url, client->username);
  if (config->buffer_size_tx > 0) client->tx_bytes = static_cast<std::size_t>(config->buffer_size_tx);
  return client;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t client, int) {
  if (client->auth == HTTP_AUTH_TYPE_BASIC && !client->username.empty()) {
    client->headers["Authorization"] = "Basic " + client->username;
  }
  if (std::string("GET ").size() + client->url.size() - authority_of(client->url).size() +
          std::string(" HTTP/1.1\r\n").size() >= client->tx_bytes) {
    return ESP_FAIL;
  }
  g_requests.push_back({client->url, client->headers});
  const auto found = g_answers.find(client->url);
  if (found == g_answers.end()) return ESP_FAIL;
  client->answer = found->second;
  client->read = 0;
  return ESP_OK;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t client) {
  client->status = client->answer.status;
  client->cached += client->answer.body.substr(0, 200);
  client->read = std::min<std::size_t>(200, client->answer.body.size());
  return esp_http_client_get_content_length(client);
}

int esp_http_client_get_status_code(esp_http_client_handle_t client) { return client->status; }

int64_t esp_http_client_get_content_length(esp_http_client_handle_t client) {
  if (client->answer.announced_length != -2) return client->answer.announced_length;
  return static_cast<int64_t>(client->answer.body.size());
}

int esp_http_client_read(esp_http_client_handle_t client, char* buffer, int len) {
  const std::size_t cached = std::min(client->cached.size(), static_cast<std::size_t>(len));
  std::memcpy(buffer, client->cached.data(), cached);
  client->cached.erase(0, cached);
  const std::size_t left = client->answer.body.size() - client->read;
  const std::size_t take = std::min(left, static_cast<std::size_t>(len) - cached);
  std::memcpy(buffer + cached, client->answer.body.data() + client->read, take);
  client->read += take;
  return static_cast<int>(cached + take);
}

int esp_http_client_read_response(esp_http_client_handle_t client, char* buffer, int len) {
  return esp_http_client_read(client, buffer, len);
}

bool esp_http_client_is_complete_data_received(esp_http_client_handle_t client) {
  return !client->answer.cut_short && client->read == client->answer.body.size();
}

esp_err_t esp_http_client_set_redirection(esp_http_client_handle_t client) {
  if (client->answer.location.empty()) return ESP_ERR_INVALID_ARG;
  if (authority_of(client->url) != authority_of(client->answer.location)) client->cached.clear();
  client->url = client->answer.location;
  return ESP_OK;
}

esp_err_t esp_http_client_set_username(esp_http_client_handle_t client, const char* username) {
  client->username = username != nullptr ? username : "";
  return ESP_OK;
}
esp_err_t esp_http_client_set_password(esp_http_client_handle_t, const char*) { return ESP_OK; }
esp_err_t esp_http_client_set_authtype(esp_http_client_handle_t client, esp_http_client_auth_type_t type) {
  client->auth = type;
  return ESP_OK;
}

esp_err_t esp_http_client_get_url(esp_http_client_handle_t client, char* url, const int len) {
  const std::size_t host = client->url.find("://") + 3;
  const std::size_t path = std::min(client->url.find('/', host), client->url.size());
  std::string authority = client->url.substr(0, path);
  if (authority.find(':', host) == std::string::npos) {
    authority += client->url.rfind("https", 0) == 0 ? ":443" : ":80";
  }
  std::snprintf(url, static_cast<std::size_t>(len), "%s%s", authority.c_str(), client->url.substr(path).c_str());
  return ESP_OK;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char* key, const char* value) {
  client->headers[key] = value;
  return ESP_OK;
}
esp_err_t esp_http_client_delete_header(esp_http_client_handle_t client, const char* key) {
  client->headers.erase(key);
  return ESP_OK;
}
esp_err_t esp_http_client_close(esp_http_client_handle_t) { return ESP_OK; }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t client) {
  delete client;
  return ESP_OK;
}

}  // extern "C"
