#pragma once

// Reading an HTTP reply from outside the radio into memory, with a ceiling: a server (or anyone
// between it and the radio) can send any length, or never stop. Over the cap, or out of memory,
// it's a failure, not a half-read body. Chunked replies are handled (HTTPClient::writeToStream).
#include <Arduino.h>
#include <HTTPClient.h>

namespace httpcap {

class Sink : public Stream {
 public:
  explicit Sink(size_t cap) : cap_(cap) {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t* b, size_t n) override {
    if (over || s.length() + n > cap_ || !s.concat((const char*)b, n)) {
      over = true;
      return 0;  // writeToStream stops
    }
    return n;
  }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }
  String s;
  bool over = false;

 private:
  size_t cap_;
};

// The body of a request already sent (GET()/POST() returned), at most cap bytes.
inline bool body(HTTPClient& http, size_t cap, String& out) {
  int size = http.getSize();  // -1: not given (chunked or until close)
  if (size > (int)cap) return false;
  Sink sink(cap);
  if (size > 0 && !sink.s.reserve(size)) return false;
  int n = http.writeToStream(&sink);
  if (n < 0 || sink.over) return false;
  out = std::move(sink.s);
  return true;
}

}  // namespace httpcap
