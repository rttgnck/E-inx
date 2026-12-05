#include "PicoJpegSession.h"

#include <Arduino.h>

#include "picojpeg.h"

#if defined(SIMULATOR)

#include <chrono>
#include <mutex>

namespace {
std::recursive_timed_mutex gDecoder;

bool takeDecoder() { return gDecoder.try_lock_for(std::chrono::milliseconds(PicoJpegSession::kWaitMs)); }
void giveDecoder() { gDecoder.unlock(); }
}  // namespace

#else

#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace {
StaticSemaphore_t gDecoderStorage;
SemaphoreHandle_t gDecoder = nullptr;
portMUX_TYPE gDecoderInitMux = portMUX_INITIALIZER_UNLOCKED;

bool takeDecoder() {
  if (gDecoder == nullptr) {
    portENTER_CRITICAL(&gDecoderInitMux);
    if (gDecoder == nullptr) gDecoder = xSemaphoreCreateRecursiveMutexStatic(&gDecoderStorage);
    portEXIT_CRITICAL(&gDecoderInitMux);
  }
  // Short waits so a task on the watchdog (the main loop) keeps feeding it while another task finishes a
  // large cover, which can take several seconds.
  const unsigned long start = millis();
  while (xSemaphoreTakeRecursive(gDecoder, pdMS_TO_TICKS(100)) != pdTRUE) {
    esp_task_wdt_reset();
    if (millis() - start >= PicoJpegSession::kWaitMs) return false;
  }
  return true;
}

void giveDecoder() { xSemaphoreGiveRecursive(gDecoder); }
}  // namespace

#endif

PicoJpegSession::PicoJpegSession() : held_(takeDecoder()) {
  if (!held_) {
    Serial.printf("[%lu] [JPEG] Decoder still busy after %lus; skipping this image\n", millis(), kWaitMs / 1000);
  }
}

PicoJpegSession::~PicoJpegSession() {
  if (!held_) return;
  pjpeg_decode_deinit();
  giveDecoder();
}
