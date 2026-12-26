#pragma once
#ifndef USE_UVC_LOCAL_PREVIEW
#include "esphome/components/image_dither/image_dither.h"
#endif
#include "esp_heap_caps.h"
#include "esphome/core/hal.h"
#include "esp_jpeg_dec.h"
#ifndef USE_UVC_LOCAL_PREVIEW
#include "esp_jpeg_enc.h"
#endif

namespace esphome::usbuvc_custom {
struct Processor {
#ifndef USE_UVC_LOCAL_PREVIEW
  image_dither::Dither *dither;
  bool mono_jpeg{true};
#endif
  uint8_t quality;
  uint8_t *pixels{}, *output{}, *packed{};
  static constexpr int CAPACITY = 256 * 1024;
  uint8_t *jpeg{};
  int length{};
  uint32_t decode_us{}, pixel_us{}, encode_us{};
  bool mono{}, encode{}, valid{};
  uint8_t sample[126];

  static uint16_t panel_order(uint16_t pixel) {
#ifdef USE_UVC_LOCAL_PREVIEW
    return __builtin_bswap16(pixel);  // JD9613 SPI wire order
#else
    return pixel;
#endif
  }

  bool setup() {
    auto allocate = [](size_t bytes) {
      return static_cast<uint8_t *>(heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    };
#ifdef USE_UVC_LOCAL_PREVIEW
    pixels = allocate(192 * 128 * 2);
    output = allocate(126 * 126 * 2);
    if (!pixels || !output) return false;
#else
    pixels = allocate(480 * 320 * 2);
    output = allocate(mono_jpeg ? 400 * 300 : 126 * 126 * 2);
    packed = allocate(15000);
    jpeg = allocate(CAPACITY);
    if (!pixels || !output || !packed || !jpeg) return false;
#endif
    // Mirror exact half-pixel ties to keep the optical center fixed.
    for (int i = 0; i < 63; ++i) {
      sample[i] = (2 * i + 1) * 128 / 252;
      sample[125 - i] = 127 - sample[i];
    }
    return true;
  }

  bool decode(uint8_t *data, size_t size) {
    jpeg_dec_config_t cfg{};
    cfg.output_type = mono ? JPEG_PIXEL_FORMAT_CbYCrY : JPEG_PIXEL_FORMAT_RGB565_LE;
    if (!mono) cfg.scale = {192, 128};
    jpeg_dec_handle_t decoder{};
    if (jpeg_dec_open(&cfg, &decoder) != JPEG_ERR_OK) return false;
    jpeg_dec_io_t io{};
    io.inbuf = data;
    io.inbuf_len = size;
    io.outbuf = pixels;
    jpeg_dec_header_info_t info{};
    bool ok = jpeg_dec_parse_header(decoder, &io, &info) == JPEG_ERR_OK;
    // The decoder can report the scaled dimensions in the header.
    ok = ok && ((info.width == 480 && info.height == 320) ||
                (!mono && info.width == 192 && info.height == 128));
#ifdef USE_UVC_LOCAL_PREVIEW
    // Never let an unsupported scale fall back to writing a full frame.
    int bytes = 0;
    ok = ok && jpeg_dec_get_outbuf_len(decoder, &bytes) == JPEG_ERR_OK && bytes == 192 * 128 * 2;
#endif
    if (ok) ok = jpeg_dec_process(decoder, &io) == JPEG_ERR_OK;
    jpeg_dec_close(decoder);
    return ok;
  }

  void process(uint8_t *data, size_t size) {
    length = 0;
    const uint32_t start = micros();
    valid = decode(data, size);
    const uint32_t decoded = micros();
    decode_us = decoded - start;
    encode_us = 0;
    if (!valid) return;
#ifndef USE_UVC_LOCAL_PREVIEW
    if (mono) {
      dither->render(pixels, packed, encode ? output : nullptr);
    } else
#endif
    {
      auto *src = reinterpret_cast<uint16_t *>(pixels);
      auto *dst = reinterpret_cast<uint16_t *>(output);
      for (int y = 0; y < 126; ++y)
        for (int x = 0; x < 126; ++x)
          *dst++ = panel_order(src[sample[y] * 192 + 32 + sample[x]]);
    }
    const uint32_t processed = micros();
    pixel_us = processed - decoded;
#ifndef USE_UVC_LOCAL_PREVIEW
    if (!encode) return;
    jpeg_enc_config_t cfg{};
    cfg.width = mono ? 400 : 126;
    cfg.height = mono ? 300 : 126;
    cfg.src_type = mono ? JPEG_PIXEL_FORMAT_GRAY : JPEG_PIXEL_FORMAT_RGB565_LE;
    cfg.subsampling = mono ? JPEG_SUBSAMPLE_GRAY : JPEG_SUBSAMPLE_420;
    cfg.quality = quality;
    jpeg_enc_handle_t encoder{};
    if (jpeg_enc_open(&cfg, &encoder) != JPEG_ERR_OK) return;
    const int bytes = mono ? 120000 : 126 * 126 * 2;
    if (jpeg_enc_process(encoder, output, bytes, jpeg, CAPACITY, &length) != JPEG_ERR_OK)
      length = 0;
    jpeg_enc_close(encoder);
    encode_us = micros() - processed;
#endif
  }
};
}
