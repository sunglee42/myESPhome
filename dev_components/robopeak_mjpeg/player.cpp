#include "player.h"
#include "esphome/core/log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp32s3/rom/tjpgd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cstring>

namespace esphome::robopeak_mjpeg {
static constexpr unsigned W = 320, H = 240, LIMIT = 256 * 1024;
struct Decoder {
  const uint8_t *pos;
  unsigned remaining;
  uint16_t *pixels;
};
static UINT input(JDEC *jd, BYTE *out, UINT count) {
  auto *d = static_cast<Decoder *>(jd->device);
  count = std::min(count, d->remaining);
  if (out) memcpy(out, d->pos, count);
  d->pos += count;
  d->remaining -= count;
  return count;
}
static UINT output(JDEC *jd, void *block, JRECT *rect) {
  auto *d = static_cast<Decoder *>(jd->device);
  const auto *rgb = static_cast<const uint8_t *>(block);
  const unsigned stride = rect->right - rect->left + 1;
  // Project each decoder tile to the corresponding output rectangle.
  unsigned top = (rect->top * H + jd->height - 1) / jd->height;
  unsigned left = (rect->left * W + jd->width - 1) / jd->width;
  for (unsigned y = top; y < H && y * jd->height / H <= rect->bottom; ++y) {
    unsigned row = (y * jd->height / H - rect->top) * stride;
    for (unsigned x = left; x < W && x * jd->width / W <= rect->right; ++x) {
      const auto *p = rgb + 3 * (row + x * jd->width / W - rect->left);
      d->pixels[y * W + x] = ((p[2] & 248) << 8) | ((p[1] & 252) << 3) | (p[0] >> 3);
    }
  }
  return 1;
}

void Player::attach(robopeak_display::RoboPeakDisplay *display) {
  display->set_stream([this]() { return take(); }, [this]() { toggle(); });
}
void Player::toggle() {
  std::lock_guard<std::mutex> guard(lock_);
  slot_ ^= 1;
  ready_ = false;
  ++generation_;
  ESP_LOGI("robopeak_mjpeg", "Stream %u selected", slot_ + 1);
}
void Player::set_url(unsigned slot, const std::string &url) {
  if (slot >= 2) return;
  std::lock_guard<std::mutex> guard(lock_);
  if (url == urls_[slot]) return;
  urls_[slot] = url;
  if (slot == slot_) {
    ready_ = false;
    ++generation_;
  }
}
const uint16_t *Player::take() {
  std::lock_guard<std::mutex> guard(lock_);
  if (!ready_) return nullptr;
  std::swap(front_, pending_);
  ready_ = false;
  return front_;
}
void Player::setup() {
  for (auto ptr : {&front_, &pending_, &back_})
    *ptr = static_cast<uint16_t *>(heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  jpeg_ = static_cast<uint8_t *>(heap_caps_malloc(LIMIT, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!front_ || !pending_ || !back_ || !jpeg_ ||
      xTaskCreate([](void *ctx) { static_cast<Player *>(ctx)->run(); }, "mjpeg", 16384, this, 2, nullptr) != pdPASS) {
    free(front_); free(pending_); free(back_); free(jpeg_);
    mark_failed();
  }
}
void Player::run() {
  for (;;) {
    unsigned gen;
    std::string url;
    {
      std::lock_guard<std::mutex> guard(lock_);
      gen = generation_.load();
      url = urls_[slot_];
    }
    if (url.starts_with("http://") || url.starts_with("https://")) receive(url, gen);
    for (int i = 0; i < 20 && generation_.load() == gen; ++i) vTaskDelay(pdMS_TO_TICKS(100));
  }
}
void Player::receive(const std::string &url, unsigned gen) {
  esp_http_client_config_t cfg{};
  cfg.url = url.c_str();
  cfg.timeout_ms = 2500;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  auto client = esp_http_client_init(&cfg);
  if (!client) return;
  if (esp_http_client_open(client, 0) == ESP_OK) {
    esp_http_client_fetch_headers(client);
    unsigned used = 0;
    uint8_t prev = 0, buffer[2048];
    alignas(4) uint8_t work[4096];
    while (generation_.load() == gen && esp_http_client_get_status_code(client) == 200) {
      int n = esp_http_client_read(client, reinterpret_cast<char *>(buffer), sizeof(buffer));
      if (n <= 0) break;
      for (int i = 0; i < n; ++i) {
        uint8_t b = buffer[i];
        if (!used && prev == 0xff && b == 0xd8) {
          jpeg_[0] = 0xff;
          used = 1;
        }
        if (used) {
          jpeg_[used++] = b;
          if (prev == 0xff && b == 0xd9) {
            Decoder d{jpeg_, used, back_};
            JDEC jd{};
            if (jd_prepare(&jd, input, work, sizeof(work), &d) == JDR_OK &&
                jd.width && jd.height && jd.width <= 1920 && jd.height <= 1080 &&
                jd_decomp(&jd, output, 0) == JDR_OK) {
              std::lock_guard<std::mutex> guard(lock_);
              if (generation_.load() == gen) {
                std::swap(back_, pending_);
                ready_ = true;
              }
            }
            used = 0;
          } else if (used == LIMIT) used = 0;
        }
        prev = b;
      }
      vTaskDelay(1);
    }
  }
  esp_http_client_cleanup(client);
}
}
