/**
 * @file BookCovers.cpp
 * @brief Definitions for BookCovers.
 */

#include "BookCovers.h"

#include <Arduino.h>
#include <Epub.h>
#include <SDCardManager.h>
#include <Xtc.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "activity/settings/LibraryIndexer.h"
#include "activity/system/SleepActivity.h"
#include "util/SdIoMutex.h"
#include "util/StringUtils.h"

namespace {

// Bump when a decoder fix changes what generated thumbnails and covers should look like.
//   2: 1.20.9-6. JPEG decodes on two tasks at once (a library rebuild making a new book's thumbnail while
//      Home or the Library drew another cover) freed each other's decoder state and saved garbled images.
//   3: 1.20.9-7. Thumbnails and decoded covers kept one source pixel per step instead of averaging all of them,
//      so thin letters and lines (the "I" in a title) went missing.
constexpr uint8_t kImagesVersion = 3;
constexpr const char* kImagesVersionPath = "/.metadata/covers.version";

bool isEpub(const std::string& path) { return StringUtils::checkFileExtension(path, ".epub"); }

bool isXtc(const std::string& path) {
  return StringUtils::checkFileExtension(path, ".xtc") || StringUtils::checkFileExtension(path, ".xtch");
}

void removeIfPresent(const std::string& path) {
  if (SdMan.exists(path.c_str())) SdMan.remove(path.c_str());
}

// Drops the cover's cached full-screen drawings (sleep screen, cover page) first: their key includes the file's
// size, which can only be read while the file is still there.
void removeCover(GfxRenderer& renderer, const std::string& path) {
  if (!SdMan.exists(path.c_str())) return;
  SleepActivity::purgeCoverDisplayCaches(renderer, path);
  SdMan.remove(path.c_str());
}

bool regenerateNow(const std::string& path, GfxRenderer& renderer) {
  SdIoMutex::Lock lock;
  if (isEpub(path)) {
    Epub epub(path, "/.metadata/epub");
    if (!epub.load()) return false;
    removeIfPresent(epub.getThumbBmpPath());
    removeIfPresent(epub.getThumbJpegPath());
    removeIfPresent(epub.getSmallThumbBmpPath());
    for (const bool cropped : {false, true}) {
      removeCover(renderer, epub.getCoverBmpPath(cropped));
      removeCover(renderer, epub.getCoverJpegPath(cropped));
    }
    return epub.generateThumbBmp();
  }
  if (isXtc(path)) {
    Xtc xtc(path, "/.metadata/xtc");
    if (!xtc.load()) return false;
    removeIfPresent(xtc.getThumbBmpPath());
    removeCover(renderer, xtc.getCoverBmpPath());
    return xtc.generateThumbBmp();
  }
  return false;
}

struct Job {
  std::string path;
  GfxRenderer* renderer = nullptr;
  bool ok = false;
  volatile bool done = false;
};

}  // namespace

namespace BookCovers {

bool supports(const std::string& bookPath) { return isEpub(bookPath) || isXtc(bookPath); }

bool regenerate(const std::string& bookPath, GfxRenderer& renderer) {
  if (!supports(bookPath)) return false;

  Job job;
  job.path = bookPath;
  job.renderer = &renderer;

  const BaseType_t created = xTaskCreate(
      [](void* parameter) {
        auto* job = static_cast<Job*>(parameter);
        job->ok = regenerateNow(job->path, *job->renderer);
        job->done = true;
        vTaskDelete(nullptr);
      },
      "ThumbRegen", LibraryIndexer::kTaskStackBytes, &job, 1, nullptr);
  if (created != pdPASS) {
    Serial.printf("[%lu] [COVERS] No memory for the thumbnail task (free %u)\n", millis(),
                  static_cast<unsigned>(ESP.getFreeHeap()));
    return false;
  }

  while (!job.done) {
    esp_task_wdt_reset();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  Serial.printf("[%lu] [COVERS] %s thumbnail for %s\n", millis(), job.ok ? "Regenerated" : "Could not regenerate",
                bookPath.c_str());
  return job.ok;
}

void rebuildAllIfMadeByOlderDecoder() {
  uint8_t stored = 0;
  {
    SdIoMutex::Lock lock;
    FsFile file = SdMan.open(kImagesVersionPath, O_RDONLY);
    if (file) {
      if (file.read(&stored, 1) != 1) stored = 0;
      file.close();
    }
  }
  if (stored == kImagesVersion) return;

  SdIoMutex::Lock lock;
  SdMan.mkdir("/.metadata");
  LibraryIndexer::requestCoverRebuild();
  FsFile file = SdMan.open(kImagesVersionPath, O_WRITE | O_CREAT | O_TRUNC);
  if (file) {
    file.write(&kImagesVersion, 1);
    file.close();
  }
  Serial.printf("[%lu] [COVERS] Images from decoder version %u: the next library refresh remakes them\n", millis(),
                static_cast<unsigned>(stored));
}

}  // namespace BookCovers
