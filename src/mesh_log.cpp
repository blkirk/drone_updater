#include "mesh_log.h"

#include <Arduino.h>
#include <Umsh.h>
#include <stdarg.h>

#include "logger.h"

#ifndef UMSH_RX_PIN
#error "UMSH_RX_PIN not set (see platformio.ini)"
#endif
#ifndef UMSH_TX_PIN
#error "UMSH_TX_PIN not set (see platformio.ini)"
#endif
#ifndef UMSH_BAUD
#define UMSH_BAUD 115200
#endif

namespace mesh_log {

namespace {

// One channel text. Well under the radio's MTU, with room for the handle
// and the "(+N dropped)" suffix.
constexpr size_t   kMsgLen     = 112;
constexpr size_t   kQueueDepth = 8;
// Spacing between sends: the channel is shared LoRa airtime.
constexpr uint32_t kMinGapMs   = 2000;
// UART receive buffer and the flow-control window granted to the radio.
constexpr size_t   kRxBuf      = 512;
constexpr uint16_t kWindow     = 240;

struct Msg {
  char text[kMsgLen];
};

HardwareSerial    s_port(1);
UmshRadio         s_radio(s_port);
QueueHandle_t     s_queue = nullptr;
volatile uint32_t s_dropped = 0;
uint8_t           s_channel[16];
char              s_handle[sizeof(config::Config::umsh_handle)];
uint8_t           s_in_flight = 0;  // ticket of the send awaiting its result

void on_result(uint8_t ticket, UmshStatus st) {
  if (ticket == s_in_flight) s_in_flight = 0;
  if (st != UMSH_STATUS_OK) logger::log("umsh: send %u result %ld", ticket, (long)st);
}

void on_reset() { logger::log("umsh: link reset, session ready again"); }

void task(void*) {
  bool     was_ready = false;
  uint32_t last_send = 0;
  bool     sent_any  = false;
  Msg      pending;
  bool     have_pending = false;

  for (;;) {
    s_radio.poll();

    bool ready = s_radio.ready();
    if (ready != was_ready) {
      if (ready) {
        logger::log("umsh: ready (mtu %u)", s_radio.mtu());
      } else {
        logger::log("umsh: not ready (status %ld)", (long)s_radio.status());
      }
      was_ready = ready;
    }

    if (!have_pending && xQueueReceive(s_queue, &pending, 0) == pdTRUE) {
      uint32_t dropped = s_dropped;
      if (dropped) {
        s_dropped = 0;  // a racing increment may be lost; it's only a count
        size_t n = strlen(pending.text);
        snprintf(pending.text + n, sizeof(pending.text) - n, " (+%lu dropped)",
                 (unsigned long)dropped);
      }
      have_pending = true;
    }

    if (have_pending && ready && s_in_flight == 0 &&
        (!sent_any || millis() - last_send >= kMinGapMs)) {
      UmshTextOptions opts;
      opts.handle = s_handle[0] ? s_handle : nullptr;
      uint8_t t = s_radio.sendText(UmshDest::channel(s_channel), pending.text, opts);
      if (t) {
        s_in_flight = t;
      } else {
        logger::log("umsh: not sent (error %ld)", (long)s_radio.lastError());
      }
      // A refused message is dropped, not retried, so a bad one can't wedge
      // the queue.
      have_pending = false;
      last_send    = millis();
      sent_any     = true;
    }

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

}  // namespace

void begin(const config::Config& cfg) {
  if (!cfg.umsh_enable || s_queue) return;
  if (!UmshAddress::parseChannel(cfg.umsh_channel, s_channel)) {
    logger::log("umsh: bad umsh_channel '%s', mesh reporting off", cfg.umsh_channel);
    return;
  }
  snprintf(s_handle, sizeof(s_handle), "%s", cfg.umsh_handle);

  s_port.setRxBufferSize(kRxBuf);
  s_port.begin(UMSH_BAUD, SERIAL_8N1, UMSH_RX_PIN, UMSH_TX_PIN);

  s_radio.onSendResult(on_result);
  s_radio.onLinkReset(on_reset);
  s_radio.setClaims(nullptr, 0);  // send-only: never take texts from other links
  s_radio.begin(kWindow);

  s_queue = xQueueCreate(kQueueDepth, sizeof(Msg));
  if (!s_queue) {
    logger::log("umsh: queue alloc failed, mesh reporting off");
    return;
  }
  xTaskCreate(task, "umsh", 4096, nullptr, 1, nullptr);
  logger::log("umsh: START channel %.8s... as '%s' (rx=%d tx=%d %d baud)", cfg.umsh_channel,
              s_handle, UMSH_RX_PIN, UMSH_TX_PIN, UMSH_BAUD);
}

void send(const char* fmt, ...) {
  if (!s_queue) return;
  Msg m;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(m.text, sizeof(m.text), fmt, ap);
  va_end(ap);
  if (xQueueSend(s_queue, &m, 0) != pdTRUE) s_dropped = s_dropped + 1;
}

}  // namespace mesh_log
