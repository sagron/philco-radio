#pragma once
// HTTPS on the framework's web server, with handshakes that don't hold each other up.
//
// The framework's own HTTPS layer (esp_https_server) does each TLS handshake inside the web server's
// one task, start to finish: a connection that opens and then says nothing (browsers open spare ones
// ahead of time) froze every other request until it timed out. Here each new connection is set aside
// while a helper task steps all pending handshakes along as their data arrives, and the connection is
// handed back to the web server once it's secure. Requests on secure connections are served as before.
#include <esp_http_server.h>

namespace tlsserver {

struct Config {
  const uint8_t* cert = nullptr;  // PEM, with its terminating NUL counted in certLen
  size_t certLen = 0;
  const uint8_t* key = nullptr;
  size_t keyLen = 0;
  uint32_t handshakeMs = 5000;  // a connection that hasn't finished its handshake by then is dropped
};

// Starts the server on hc.server_port. hc.open_fn and hc.close_fn must be unset (this uses them). The certificate and
// key are copied, so the caller may free them afterwards.
esp_err_t start(httpd_handle_t* out, httpd_config_t& hc, const Config& tc);
esp_err_t stop(httpd_handle_t h);

}  // namespace tlsserver
