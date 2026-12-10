#pragma once
#include <Arduino.h>

// Backend selector: 1 = Links2004 arduinoWebSockets (one frame per chunk — needed for
// real-time streaming); 0 = ArduinoHttpClient (128 B TX buffer, sub-framed — too slow
// for sustained streaming, kept for reference). Only the selected .cpp compiles.
#define TRANSPORT_BACKEND_L2004 1

// WebSocket-over-TLS transport, abstracted so the backend is swappable. Used only
// from net's core-0 task, so it needs no thread-safety. connect() performs the TLS
// handshake AND the HTTP upgrade in one call. Backend selected at build time
// (transport_ahc.cpp = ArduinoHttpClient; transport_l2004.cpp = Links2004, later).
namespace transport {
  // Largest inbound TEXT frame kept, terminator included. A `read` with a speaker label
  // and several confidence reasons measured 541 B against the old 512 B buffers, so it was
  // truncated, failed to parse and was dropped without a trace; a 15 s transcript, or one
  // with \uXXXX escapes, can exceed it too. A longer frame is now logged and dropped whole.
  constexpr size_t RX_MAX = 2048;

  bool   connect(const char* host, uint16_t port, const char* path);  // true on HTTP 101
  bool   sendText(const char* s);                                     // one TEXT frame
  bool   sendBin(const uint8_t* data, size_t n);                      // one BINARY frame (Stage 5)
  size_t poll(char* buf, size_t cap);   // one inbound TEXT frame -> buf (0-terminated); 0 if none
  bool   connected();
  void   close();
}
