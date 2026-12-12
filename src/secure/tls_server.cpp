// HTTPS on the framework's web server, with handshakes that don't hold each other up (tls_server.h).
//
// Based on ESP-IDF's esp_https_server (https_server.c, Apache-2.0, Espressif Systems), release/v5.5.
// What differs: the framework's version runs each handshake to the end inside the web server's
// task. Here open() only prepares the connection and marks its session "in use elsewhere", the
// flag the server's own asynchronous requests use, so the server neither waits on it nor reads from
// it. A helper task (made while there are handshakes to do) steps every pending handshake as its
// data arrives, then gives the connection back to the server, or has it closed if it failed or ran
// out of time. The sessions' records are the server's own: this needs the framework's
// esp_http_server, matched to the field below and checked at run time.
#include "tls_server.h"

#include <Arduino.h>
#include <esp_tls.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl_ticket.h>

#include <cstring>
#include <mutex>

#include "../mem.h"

// The start of the web server's record for one connection (struct sock_db in esp_http_server's
// esp_httpd_priv.h, IDF release/v5.5), up to the flag this sets. open() checks the copy matches the
// server's (fd and transport context in the right places) before trusting it, and falls back to a
// handshake in place (the framework's way) if not.
namespace {
struct SockDbHead {
  int fd;
  void* ctx;
  bool ignore_sess_ctx_changes;
  void* transport_ctx;
  httpd_handle_t handle;
  httpd_free_ctx_fn_t free_ctx;
  httpd_free_ctx_fn_t free_transport_ctx;
  httpd_send_func_t send_fn;
  httpd_recv_func_t recv_fn;
  httpd_pending_func_t pending_fn;
  uint64_t lru_counter;
  bool lru_socket;
  char pending_data[128];  // PARSER_BLOCK_SIZE
  size_t pending_len;
  bool for_async_req;  // set: the server leaves the connection alone (no reads, no LRU purge)
};
}  // namespace

extern "C" SockDbHead* httpd_sess_get(httpd_handle_t hd, int sockfd);  // esp_http_server, not static

namespace tlsserver {
namespace {

enum class State : uint8_t { Handshaking, Done, Failed, Ready };

struct Conn {
  esp_tls_t* tls;
  httpd_handle_t hd;
  int fd;
  uint32_t started;
  uint32_t limitMs;
  uint32_t lastIo;  // last read or write once secure (or when it was handed back)
  State state;
  bool fresh;      // not stepped yet: its hello may already be waiting
  bool wantWrite;  // mbedTLS last wanted to send (the socket's buffer was full)
  bool listed;  // in pending[] (the helper task's)
};

// Session tickets: a browser coming back (a new connection after a page change, or after Wi-Fi lost
// a few packets) shows the ticket from its last visit and skips the key exchange, the slow part of
// a handshake here (a round trip less, and no ECDHE on the radio). The framework's HTTPS layer was
// built without them, so they're set on each connection's TLS settings here.
struct Tickets {
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_ssl_ticket_context ctx;
};

struct Server {
  esp_tls_cfg_server_t cfg;
  uint32_t handshakeMs;
  int maxSessions;
  Tickets* tickets;  // null if they couldn't be set up: full handshakes, as before
};

constexpr int MAX_PENDING = 16;
std::mutex mu;  // pending[], and each listed Conn's handshake
Conn* pending[MAX_PENDING];
int nPending = 0;
bool layoutBad = false;  // the session record didn't match: handshakes happen in place

void handshakeWork();
mem::OnDemand helper("tlshandshake", 8192, handshakeWork, 5);  // the web server's own priority

void peerOf(int fd, char* out, size_t n) {
  sockaddr_storage ss = {};
  socklen_t l = sizeof ss;
  out[0] = 0;
  if (lwip_getpeername(fd, (sockaddr*)&ss, &l) != 0) return;
  if (ss.ss_family == AF_INET6) {
    const uint8_t* b = ((const sockaddr_in6*)&ss)->sin6_addr.s6_addr;
    snprintf(out, n, "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);  // IPv4 inside IPv6 (::ffff:a.b.c.d)
  } else {
    inet_ntoa_r(((const sockaddr_in*)&ss)->sin_addr, out, n);
  }
}

void setBlocking(int fd, bool blocking) {
  int fl = fcntl(fd, F_GETFL, 0);
  if (fl < 0) return;
  fcntl(fd, F_SETFL, blocking ? (fl & ~O_NONBLOCK) : (fl | O_NONBLOCK));
}

void unlist(Conn* c) {  // with mu held
  if (!c->listed) return;
  for (int i = 0; i < nPending; i++) {
    if (pending[i] != c) continue;
    pending[i] = pending[--nPending];
    break;
  }
  c->listed = false;
}

// The server closes a socket (any time, any state). It closes it before it frees our record, so
// take it off the helper's list first: the helper must never step a closed socket, whose number
// another task may already have reused.
void sslClose(httpd_handle_t hd, int fd) {
  Conn* c = static_cast<Conn*>(httpd_sess_get_transport_ctx(hd, fd));
  {
    std::lock_guard<std::mutex> l(mu);  // waits out a handshake step in progress on it
    if (c) unlist(c);
  }
  close(fd);
}

// Then it frees what we made for the connection.
void closeConn(void* ctx) {
  Conn* c = static_cast<Conn*>(ctx);
  {
    std::lock_guard<std::mutex> l(mu);
    unlist(c);  // already done by sslClose; kept in case the record goes without a close
  }
  esp_tls_server_session_delete(c->tls);
  free(c);
}

struct HandBack {
  httpd_handle_t hd;
  int fd;
};

// In the web server's task (queued by the helper): the handshake on this socket is over. The socket
// may have closed meanwhile and its number gone to a newer connection (still handshaking): only a
// finished handshake is acted on.
void handBackWork(void* arg) {
  HandBack hb = *static_cast<HandBack*>(arg);
  free(arg);
  SockDbHead* sd = httpd_sess_get(hb.hd, hb.fd);
  if (!sd || sd->fd != hb.fd || !sd->transport_ctx || sd->free_transport_ctx != closeConn) return;
  Conn* c = static_cast<Conn*>(sd->transport_ctx);
  if (c->state == State::Done) {
    c->state = State::Ready;
    c->lastIo = millis();
    sd->for_async_req = false;  // the server reads it from its next round on
    // Freshly secured, its request on the way: when every slot is taken the server closes the
    // connection used least recently, which would otherwise be this one, unused so far.
    httpd_sess_update_lru_counter(hb.hd, hb.fd);
  } else if (c->state == State::Failed) {
    sd->for_async_req = false;
    httpd_sess_trigger_close(hb.hd, hb.fd);
  }
}

void queueHandBack(Conn* c) {
  auto* hb = static_cast<HandBack*>(malloc(sizeof(HandBack)));
  if (hb) {
    hb->hd = c->hd;
    hb->fd = c->fd;
    if (httpd_queue_work(c->hd, handBackWork, hb) == ESP_OK) return;
    free(hb);
  }
  // The server is stopping (it closes every connection itself) or memory ran out: the connection
  // stays set aside until the server closes it.
  log_w("tls: couldn't hand a connection back to the web server");
}

// One step for every pending handshake whose data has come (or that has something to send).
// Returns false once nothing is pending.
bool stepAll() {
  fd_set rd, wr;
  FD_ZERO(&rd);
  FD_ZERO(&wr);
  int maxfd = -1;
  {
    std::lock_guard<std::mutex> l(mu);
    if (nPending == 0) return false;
    for (int i = 0; i < nPending; i++) {
      FD_SET(pending[i]->fd, &rd);
      if (pending[i]->wantWrite) FD_SET(pending[i]->fd, &wr);
      if (pending[i]->fd > maxfd) maxfd = pending[i]->fd;
    }
  }
  // A short wait, so a connection added meanwhile is picked up soon.
  timeval tv = {0, 10 * 1000};
  select(maxfd + 1, &rd, &wr, nullptr, &tv);

  std::lock_guard<std::mutex> l(mu);
  uint32_t now = millis();
  for (int i = 0; i < nPending;) {
    Conn* c = pending[i];
    int ret = c->wantWrite ? ESP_TLS_ERR_SSL_WANT_WRITE : ESP_TLS_ERR_SSL_WANT_READ;
    if (c->fresh || FD_ISSET(c->fd, &rd) || FD_ISSET(c->fd, &wr)) {
      c->fresh = false;
      ret = esp_tls_server_session_continue_async(c->tls);
      c->wantWrite = ret == ESP_TLS_ERR_SSL_WANT_WRITE;
    }
    bool done = ret == 0;
    bool waiting = ret == ESP_TLS_ERR_SSL_WANT_READ || ret == ESP_TLS_ERR_SSL_WANT_WRITE;
    if (waiting && now - c->started < c->limitMs) {
      i++;
      continue;
    }
    if (done) {
      esp_tls_set_conn_state(c->tls, ESP_TLS_DONE);  // esp-tls reads and writes only once it's set
      setBlocking(c->fd, true);  // the server's reads wait (up to its timeout), as before
      c->state = State::Done;
    } else {
      char ip[16];
      peerOf(c->fd, ip, sizeof ip);
      if (waiting) log_w("tls: dropped a connection from %s that didn't finish its handshake in %u ms", ip, (unsigned)c->limitMs);
      else log_w("tls: handshake with %s failed (-0x%04x)", ip, (unsigned)-ret);
      c->state = State::Failed;
    }
    pending[i] = pending[--nPending];
    c->listed = false;
    queueHandBack(c);
  }
  return true;
}

void handshakeWork() {
  while (stepAll()) {
  }
}

// The framework's way, for when the session record can't be set aside: the whole handshake now.
int handshakeInPlace(Conn* c) {
  int ret;
  while ((ret = esp_tls_server_session_continue_async(c->tls)) != 0) {
    if (ret != ESP_TLS_ERR_SSL_WANT_READ && ret != ESP_TLS_ERR_SSL_WANT_WRITE) return ret;
    if (millis() - c->started > c->limitMs) return ESP_ERR_ESP_TLS_SERVER_HANDSHAKE_TIMEOUT;
    vTaskDelay(1);  // the socket doesn't wait for data itself
  }
  esp_tls_set_conn_state(c->tls, ESP_TLS_DONE);
  return 0;
}

int sslRecv(httpd_handle_t hd, int fd, char* buf, size_t len, int flags) {
  Conn* c = static_cast<Conn*>(httpd_sess_get_transport_ctx(hd, fd));
  if (!c || c->state != State::Ready) return HTTPD_SOCK_ERR_FAIL;
  c->lastIo = millis();
  return esp_tls_conn_read(c->tls, buf, len);
}

int sslSend(httpd_handle_t hd, int fd, const char* buf, size_t len, int flags) {
  Conn* c = static_cast<Conn*>(httpd_sess_get_transport_ctx(hd, fd));
  if (!c || c->state != State::Ready) return HTTPD_SOCK_ERR_FAIL;
  c->lastIo = millis();
  return esp_tls_conn_write(c->tls, buf, len);
}

int sslPending(httpd_handle_t hd, int fd) {
  Conn* c = static_cast<Conn*>(httpd_sess_get_transport_ctx(hd, fd));
  if (!c || c->state != State::Ready) return 0;
  return esp_tls_get_bytes_avail(c->tls);
}

// Keep a slot free. When every slot is taken the server makes room by closing the connection it
// used least recently, and that can be one whose request is waiting its turn while the server
// sends a big file on another: the browser gets an empty answer. So when a new connection takes
// the last free slot, close the oldest one that's truly idle (nothing waiting to be read, not a
// screen's WebSocket, not mid-handshake, quiet for 2 s) now, before the server has to choose.
void keepSlotFree(httpd_handle_t hd, int newFd, int maxSessions) {
  size_t n = 16;
  int fds[16];
  if (httpd_get_client_list(hd, &n, fds) != ESP_OK || (int)n < maxSessions) return;
  SockDbHead* victim = nullptr;
  for (size_t i = 0; i < n; i++) {
    if (fds[i] == newFd || httpd_ws_get_fd_info(hd, fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) continue;
    SockDbHead* sd = httpd_sess_get(hd, fds[i]);
    if (!sd || sd->fd != fds[i] || sd->for_async_req || sd->free_transport_ctx != closeConn || sd->pending_len) continue;
    Conn* c = static_cast<Conn*>(sd->transport_ctx);
    if (!c || c->state != State::Ready || esp_tls_get_bytes_avail(c->tls) > 0) continue;
    // Quiet for a while: one just secured (its request on the way) or just answered isn't idle.
    if (millis() - c->lastIo < 2000) continue;
    int waiting = 0;
    if (lwip_ioctl(fds[i], FIONREAD, &waiting) == 0 && waiting > 0) continue;  // a request has come in
    if (!victim || sd->lru_counter < victim->lru_counter) victim = sd;
  }
  if (victim) {
    char ip[16];
    peerOf(victim->fd, ip, sizeof ip);
    log_w("tls: all %d connections in use: closed an idle one from %s", maxSessions, ip);
    httpd_sess_trigger_close(hd, victim->fd);
  } else {
    log_w("tls: all %d connections in use and none idle: the server will close its least recently used", maxSessions);
  }
}

esp_err_t sslOpen(httpd_handle_t hd, int fd) {
  Server* s = static_cast<Server*>(httpd_get_global_transport_ctx(hd));
  esp_tls_t* tls = esp_tls_init();
  if (!tls) return ESP_ERR_NO_MEM;
  setBlocking(fd, false);  // mbedTLS answers "want read" instead of waiting
  if (esp_tls_server_session_init(&s->cfg, fd, tls) != ESP_OK) {
    esp_tls_server_session_delete(tls);
    return ESP_FAIL;
  }
  // This connection's TLS settings are its own (esp-tls makes one per connection).
  if (s->tickets)
    if (auto* ssl = static_cast<mbedtls_ssl_context*>(esp_tls_get_ssl_context(tls)))
      mbedtls_ssl_conf_session_tickets_cb(const_cast<mbedtls_ssl_config*>(mbedtls_ssl_context_get_config(ssl)),
                                          mbedtls_ssl_ticket_write, mbedtls_ssl_ticket_parse, &s->tickets->ctx);
  Conn* c = static_cast<Conn*>(calloc(1, sizeof(Conn)));
  if (!c) {
    esp_tls_server_session_delete(tls);
    return ESP_ERR_NO_MEM;
  }
  c->tls = tls;
  c->hd = hd;
  c->fd = fd;
  c->started = millis();
  c->limitMs = s->handshakeMs;
  c->state = State::Handshaking;
  c->fresh = true;
  httpd_sess_set_transport_ctx(hd, fd, c, closeConn);
  httpd_sess_set_send_override(hd, fd, sslSend);
  httpd_sess_set_recv_override(hd, fd, sslRecv);
  httpd_sess_set_pending_override(hd, fd, sslPending);

  SockDbHead* sd = layoutBad ? nullptr : httpd_sess_get(hd, fd);
  bool matches = sd && sd->fd == fd && sd->transport_ctx == c && sd->free_transport_ctx == closeConn &&
                 sd->recv_fn == sslRecv && sd->pending_fn == sslPending && !sd->for_async_req;
  if (!layoutBad && !matches) {
    layoutBad = true;
    log_e("tls: the web server's session record isn't what this was built for; handshakes will wait on each other");
  }
  if (layoutBad) {  // c is freed by closeConn when the server closes the socket
    int ret = handshakeInPlace(c);
    setBlocking(fd, true);
    if (ret != 0) return ESP_FAIL;
    c->state = State::Ready;
    return ESP_OK;
  }

  {
    std::lock_guard<std::mutex> l(mu);
    if (nPending >= MAX_PENDING) return ESP_FAIL;  // the server closes it, and closeConn frees c
    sd->for_async_req = true;
    pending[nPending++] = c;
    c->listed = true;
  }
  if (!layoutBad) keepSlotFree(hd, fd, s->maxSessions);
  helper.kick();
  return ESP_OK;
}

void freeTickets(Tickets* t) {
  if (!t) return;
  mbedtls_ssl_ticket_free(&t->ctx);
  mbedtls_ctr_drbg_free(&t->drbg);
  mbedtls_entropy_free(&t->entropy);
  free(t);
}

Tickets* makeTickets() {
  auto* t = static_cast<Tickets*>(calloc(1, sizeof(Tickets)));
  if (!t) return nullptr;
  mbedtls_entropy_init(&t->entropy);
  mbedtls_ctr_drbg_init(&t->drbg);
  mbedtls_ssl_ticket_init(&t->ctx);
  // A ticket is good for 4 hours; its key is made fresh each time the server starts.
  if (mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->entropy, nullptr, 0) != 0 ||
      mbedtls_ssl_ticket_setup(&t->ctx, mbedtls_ctr_drbg_random, &t->drbg, MBEDTLS_CIPHER_AES_256_GCM, 4 * 3600) != 0) {
    log_w("tls: session tickets couldn't be set up; every connection does a full handshake");
    freeTickets(t);
    return nullptr;
  }
  return t;
}

void freeServer(void* ctx) {
  Server* s = static_cast<Server*>(ctx);
  freeTickets(s->tickets);
  free((void*)s->cfg.servercert_buf);
  if (s->cfg.serverkey_buf) {
    memset((void*)s->cfg.serverkey_buf, 0, s->cfg.serverkey_bytes);
    free((void*)s->cfg.serverkey_buf);
  }
  free(s);
}

uint8_t* copyOf(const uint8_t* p, size_t n) {
  auto* q = static_cast<uint8_t*>(malloc(n));
  if (q) memcpy(q, p, n);
  return q;
}

}  // namespace

esp_err_t start(httpd_handle_t* out, httpd_config_t& hc, const Config& tc) {
  if (!tc.cert || !tc.certLen || !tc.key || !tc.keyLen || hc.open_fn || hc.close_fn) return ESP_ERR_INVALID_ARG;
  Server* s = static_cast<Server*>(calloc(1, sizeof(Server)));
  if (!s) return ESP_ERR_NO_MEM;
  s->handshakeMs = tc.handshakeMs;
  s->maxSessions = hc.max_open_sockets;
  s->cfg.servercert_buf = copyOf(tc.cert, tc.certLen);
  s->cfg.servercert_bytes = tc.certLen;
  s->cfg.serverkey_buf = copyOf(tc.key, tc.keyLen);
  s->cfg.serverkey_bytes = tc.keyLen;
  s->cfg.tls_handshake_timeout_ms = tc.handshakeMs;
  s->tickets = makeTickets();
  if (!s->cfg.servercert_buf || !s->cfg.serverkey_buf) {
    freeServer(s);
    return ESP_ERR_NO_MEM;
  }
  hc.global_transport_ctx = s;
  hc.global_transport_ctx_free_fn = freeServer;
  hc.open_fn = sslOpen;
  hc.close_fn = sslClose;
  esp_err_t e = httpd_start(out, &hc);
  hc.open_fn = nullptr;
  hc.close_fn = nullptr;
  if (e != ESP_OK) freeServer(s);
  return e;
}

esp_err_t stop(httpd_handle_t h) { return httpd_stop(h); }

}  // namespace tlsserver
