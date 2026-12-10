#include "transport.h"
#if TRANSPORT_BACKEND_L2004

#include "../logx.h"
#include "certs.h"                // Google Trust Services roots (R1-R4)
#include <WebSocketsClient.h>     // Links2004 arduinoWebSockets
#include <string.h>
#include <esp_heap_caps.h>

// DIAGNOSTIC: 1 = beginSSL insecure (skip cert validation) to isolate whether the
// connect failure is TLS-cert vs the WS upgrade. Set back to 0 once diagnosed.
#define L2004_INSECURE 1

// Links2004 backend: event-callback + loop() model, adapted to the poll() interface.
// sendBIN() sends a full chunk as ONE frame (no sub-framing), which is what makes
// real-time streaming feasible. Used only from net's core-0 task (single-threaded).

namespace {
  WebSocketsClient* ws = nullptr;
  bool connected_ = false;

  // Small ring of inbound TEXT frames. onEvent (producer) runs synchronously inside
  // ws->loop(), same thread as poll() (consumer) -- no cross-core, no locking needed.
  // 8 x 2 KB lives in PSRAM (allocated once, on the first connect): internal RAM is what
  // the TLS handshake allocates from, so it is kept for mbedtls.
  const int    RXN   = 8;
  const size_t RXCAP = transport::RX_MAX;
  char*  rxbuf = nullptr;                      // RXN slots of RXCAP bytes
  size_t rxlen[RXN] = {0};
  int   rxHead = 0, rxTail = 0;

  bool allocRx() {
    if (rxbuf) return true;
    rxbuf = (char*)heap_caps_malloc(RXN * RXCAP, MALLOC_CAP_SPIRAM);
    if (!rxbuf) rxbuf = (char*)heap_caps_malloc(RXN * RXCAP, MALLOC_CAP_8BIT);
    if (!rxbuf) LOG_ERR("transport: rx ring alloc failed (%u B)", (unsigned)(RXN * RXCAP));
    return rxbuf != nullptr;
  }

  void onEvent(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
      case WStype_CONNECTED:    connected_ = true;  LOG_INFO("transport: ws connected"); break;
      case WStype_DISCONNECTED: connected_ = false; LOG_WARN("transport: ws disconnected"); break;
      case WStype_TEXT: {
        if (length >= RXCAP) {                // a cut frame never parses: say so, drop it whole
          LOG_WARN("transport: %u B text frame over the %u B cap -- dropped",
                   (unsigned)length, (unsigned)(RXCAP - 1));
          break;
        }
        int next = (rxHead + 1) % RXN;
        if (next != rxTail) {                 // drop if the ring is full
          char* slot = rxbuf + (size_t)rxHead * RXCAP;
          memcpy(slot, payload, length);
          slot[length] = 0;
          rxlen[rxHead] = length;
          rxHead = next;
        } else {
          LOG_WARN("transport: rx ring full -- %u B frame dropped", (unsigned)length);
        }
        break;
      }
      default: break;                          // BIN/PING/PONG/fragment ignored
    }
  }
}

bool transport::connect(const char* host, uint16_t port, const char* path) {
  close();
  if (!allocRx()) return false;
  ws = new WebSocketsClient();
  ws->onEvent(onEvent);
  // Leave _reconnectInterval at its 500 ms default: a huge value makes loop()'s
  // "(millis - lastFail) < interval" gate always true, so it never attempts the
  // connect. net owns the OUTER reconnect; on DISCONNECTED it close()s us at once,
  // so the library's internal retry never competes with net's state machine.
  connected_ = false;
  rxHead = rxTail = 0;
#if L2004_INSECURE
  ws->beginSSL(host, port, path);                        // DIAGNOSTIC: skip cert validation
#else
  ws->beginSslWithCA(host, port, path, GTS_ROOTS_PEM);   // TLS handshake + WS upgrade
#endif

  uint32_t start = millis();                   // pump until connected (event) or timeout
  while (!connected_ && millis() - start < 15000) {
    ws->loop();
    delay(5);
  }
  if (!connected_) { LOG_WARN("transport: ws connect timeout"); close(); return false; }
  return true;
}

bool transport::sendText(const char* s) { return ws && ws->sendTXT(s); }

bool transport::sendBin(const uint8_t* data, size_t n) {
  return ws && ws->sendBIN(data, n);           // whole chunk, one frame
}

size_t transport::poll(char* buf, size_t cap) {
  if (!ws) return 0;
  ws->loop();                                  // pump; onEvent fills the ring
  if (rxTail == rxHead) return 0;
  size_t n = rxlen[rxTail];
  if (n >= cap) n = cap - 1;
  memcpy(buf, rxbuf + (size_t)rxTail * RXCAP, n);
  buf[n] = 0;
  rxTail = (rxTail + 1) % RXN;
  return n;
}

bool transport::connected() { return ws && connected_; }

void transport::close() {
  if (ws) { ws->disconnect(); delete ws; ws = nullptr; }
  connected_ = false;
}

#endif  // TRANSPORT_BACKEND_L2004
