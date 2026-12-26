#ifdef USE_ESP32

#include "usbuvc_custom.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/application.h"

#include <cstring>
#include <sstream>
#include <algorithm>
#include "esp_heap_caps.h"

namespace esphome {
namespace usbuvc_custom {

static const char *const TAG = "usbuvc_custom";

// Prefer the flash-aware name API; retain compatibility with ESPHome 2026.10.
template<typename T>
static auto camera_log_name(T *camera, int) -> decltype(camera->get_log_name()) {
  return camera->get_log_name();
}
template<typename T>
static const LogString *camera_log_name(T *camera, long) {
  return reinterpret_cast<const LogString *>(camera->get_name().c_str());
}


// ===========================================================================
// Constantes dépendantes de la cible
//
// ESP32-S3 — USB Full-Speed (12 Mbps)
//   • RAM limitée (~512 KB DRAM, PSRAM externe via SPI)
//   • Micro-frame USB = 1 ms  → latence callback modérée
//   • Stacks modestes, priorités standard
//
// ESP32-P4 — USB High-Speed (480 Mbps)
//   • 32 MB PSRAM interne hautes performances
//   • Micro-frame USB = 125 µs → la tâche USB lib doit répondre très vite
//   • CPU RISC-V dual-core 400 MHz : on peut monter les priorités sans risque
//   • Stacks plus larges car le driver HS empile plus de contexte d'interruption
// ===========================================================================

#if CONFIG_IDF_TARGET_ESP32P4

// --- ESP32-P4 (USB High-Speed) -------------------------------------------
// Stacks : 6 KB pour la lib, 8 KB pour la tâche connect/UVC
// (le driver HS charge plus de contexte en isochronous haute bande passante)
static constexpr uint32_t    USB_LIB_TASK_STACK     = 6144;
static constexpr uint32_t    UVC_CONNECT_TASK_STACK  = 8192;
// Priorités hautes pour respecter les micro-frames à 125 µs
// (configMAX_PRIORITIES = 25 sur IDF ; on reste sous 20 pour laisser
//  de la marge au watchdog IDF qui tourne à priorité 22)
static constexpr UBaseType_t USB_LIB_TASK_PRIO       = 18;
static constexpr UBaseType_t UVC_TASK_PRIO            = 17;
// Affinité : Core 1 (Core 0 = main loop ESPHome + WiFi via esp32_hosted)
static constexpr BaseType_t  USB_LIB_CORE             = 1;
static constexpr BaseType_t  UVC_CONNECT_CORE         = 1;

#elif CONFIG_IDF_TARGET_ESP32S31

// --- ESP32-S31 (USB High-Speed) -------------------------------------------
// Stacks : 6 KB pour la lib, 8 KB pour la tâche connect/UVC
// (le driver HS charge plus de contexte en isochronous haute bande passante)
static constexpr uint32_t    USB_LIB_TASK_STACK     = 6144;
static constexpr uint32_t    UVC_CONNECT_TASK_STACK  = 8192;
// Priorités hautes pour respecter les micro-frames à 125 µs
// (configMAX_PRIORITIES = 25 sur IDF ; on reste sous 20 pour laisser
//  de la marge au watchdog IDF qui tourne à priorité 22)
static constexpr UBaseType_t USB_LIB_TASK_PRIO       = 18;
static constexpr UBaseType_t UVC_TASK_PRIO            = 17;
// Affinité : Core 1 (Core 0 = main loop ESPHome + WiFi via esp32_hosted)
static constexpr BaseType_t  USB_LIB_CORE             = tskNO_AFFINITY;
static constexpr BaseType_t  UVC_CONNECT_CORE         = tskNO_AFFINITY;


#elif CONFIG_IDF_TARGET_ESP32S3

// --- ESP32-S3 (USB Full-Speed) --------------------------------------------
// Stacks : 4 KB suffit largement en FS
// Priorités : 15/14 — en-dessous des tâches WiFi IDF (~19) mais
//             au-dessus du main loop ESPHome (~5)
static constexpr uint32_t    USB_LIB_TASK_STACK     = 4096;
static constexpr uint32_t    UVC_CONNECT_TASK_STACK  = 4096;
static constexpr UBaseType_t USB_LIB_TASK_PRIO       = 15;
static constexpr UBaseType_t UVC_TASK_PRIO            = 14;
// tskNO_AFFINITY : le scheduler choisit le cœur disponible
static constexpr BaseType_t  USB_LIB_CORE             = tskNO_AFFINITY;
static constexpr BaseType_t  UVC_CONNECT_CORE         = tskNO_AFFINITY;

#else
// --- Autre cible ESP32 (S2, C3, …) : valeurs conservatives --------------
static constexpr uint32_t    USB_LIB_TASK_STACK     = 4096;
static constexpr uint32_t    UVC_CONNECT_TASK_STACK  = 4096;
static constexpr UBaseType_t USB_LIB_TASK_PRIO       = 15;
static constexpr UBaseType_t UVC_TASK_PRIO            = 14;
static constexpr BaseType_t  USB_LIB_CORE             = tskNO_AFFINITY;
static constexpr BaseType_t  UVC_CONNECT_CORE         = tskNO_AFFINITY;
#endif

// Profondeur de la queue inter-tâches (frames en attente de dispatch)
static constexpr uint8_t FRAME_QUEUE_DEPTH = 1;

// ===========================================================================
// Callbacks statiques UVC  (contexte : tâche driver UVC, pas le main loop)
// ===========================================================================

#ifdef CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK
static bool uvc_enum_filter_callback(const usb_device_desc_t *dev_desc,
                                     uint8_t *bConfigurationValue) {
  ESP_LOGI("usbuvc_custom_enum", "Device enumerated:");
  ESP_LOGI("usbuvc_custom_enum", "  VID=0x%04X PID=0x%04X", dev_desc->idVendor, dev_desc->idProduct);
  ESP_LOGI("usbuvc_custom_enum", "  bDeviceClass=0x%02X bDeviceSubClass=0x%02X",
           dev_desc->bDeviceClass, dev_desc->bDeviceSubClass);
  ESP_LOGI("usbuvc_custom_enum", "  bcdUSB=0x%04X bMaxPacketSize0=%u",
           dev_desc->bcdUSB, dev_desc->bMaxPacketSize0);
  *bConfigurationValue = 1;  // use first configuration
  return true;  // enumerate this device
}
#endif

static void uvc_driver_event_callback(const uvc_host_driver_event_data_t *event, void *user_ctx) {
  auto *self = static_cast<UsbUvcCamera *>(user_ctx);
  if (self == nullptr || event == nullptr)
    return;
  self->on_driver_event_(event);
}

static bool uvc_frame_callback(const uvc_host_frame_t *frame, void *user_ctx) {
  auto *self = static_cast<UsbUvcCamera *>(user_ctx);
  if (self == nullptr || frame == nullptr)
    return true;
  return self->on_frame_(frame);
}

static void uvc_stream_callback(const uvc_host_stream_event_data_t *event, void *user_ctx) {
  auto *self = static_cast<UsbUvcCamera *>(user_ctx);
  if (self == nullptr || event == nullptr)
    return;
  self->on_stream_event_(event);
}

// ===========================================================================
// UsbUvcImage
// ===========================================================================

UsbUvcImage::UsbUvcImage(const uvc_host_frame_t *frame, uint8_t requesters,
                          uvc_host_stream_hdl_t stream_hdl)
    : data_(const_cast<uint8_t *>(frame->data)),
      len_(frame->data_len),
      requesters_(requesters),
      driver_frame_(frame),
      stream_hdl_(stream_hdl) {}

UsbUvcImage::UsbUvcImage(uint8_t *data, size_t len, uint8_t requesters)
    : data_(data), len_(len), requesters_(requesters),
      driver_frame_(nullptr), stream_hdl_(nullptr) {}

UsbUvcImage::~UsbUvcImage() {
  if (this->driver_frame_ != nullptr && this->stream_hdl_ != nullptr) {
    // Zero-copy: return buffer to UVC driver
    uvc_host_frame_return(this->stream_hdl_,
        const_cast<uvc_host_frame_t *>(this->driver_frame_));

  }
  this->data_ = nullptr;
}

bool UsbUvcImage::was_requested_by(camera::CameraRequester requester) const {
  return (this->requesters_ & (1U << static_cast<uint8_t>(requester))) != 0;
}

// ===========================================================================
// UsbUvcImageReader
// ===========================================================================

void UsbUvcImageReader::set_image(std::shared_ptr<camera::CameraImage> image) {
  this->image_  = std::static_pointer_cast<UsbUvcImage>(image);
  this->offset_ = 0;
}

size_t UsbUvcImageReader::available() const {
  if (!this->image_)
    return 0;
  return this->image_->get_data_length() - this->offset_;
}

uint8_t *UsbUvcImageReader::peek_data_buffer() {
  return this->image_->get_data_buffer() + this->offset_;
}

void UsbUvcImageReader::consume_data(size_t consumed) {
  this->offset_ += consumed;
}

void UsbUvcImageReader::return_image() {
  this->image_.reset();
}

// ===========================================================================
// Constructeurs des triggers
// ===========================================================================

UsbUvcStreamStartTrigger::UsbUvcStreamStartTrigger(UsbUvcCamera *parent) {
  parent->add_stream_start_trigger(this);
}
UsbUvcStreamStopTrigger::UsbUvcStreamStopTrigger(UsbUvcCamera *parent) {
  parent->add_stream_stop_trigger(this);
}
UsbUvcImageTrigger::UsbUvcImageTrigger(UsbUvcCamera *parent) {
  parent->add_image_trigger(this);
}

// ===========================================================================
// UsbUvcCamera — cycle de vie ESPHome
// ===========================================================================

void UsbUvcCamera::setup() {
#ifdef USE_UVC_LOCAL_PREVIEW
  // Wait for the panel power sequence and countdown.
}
void UsbUvcCamera::start_host() {
  if (frame_queue_ || is_failed()) return;
  mode_ = 1;
  ESP_LOGI(TAG, "Local esp_new_jpeg 192x128 -> 126x126 RGB565, no encoder");
#endif
#ifndef USE_UVC_LOCAL_PREVIEW
  // Enregistre cette instance comme la caméra globale.
  // L'API server appelle camera::Camera::instance() pour obtenir ce pointeur.
  camera::Camera::global_camera = this;
#endif

  this->last_update_       = millis();
  this->last_idle_request_ = millis();

  if (!processor_.setup() || xTaskCreate([](void *arg) {
        auto *camera = static_cast<UsbUvcCamera *>(arg);
        for (;;) {
          ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
          auto *frame = camera->job_;
          camera->processor_.process(const_cast<uint8_t *>(frame->data), frame->data_len);
          camera->done_ = true;
          App.wake_loop_threadsafe();
        }
      }, "uvc_pixels", 8192, this, 2, &worker_) != pdPASS) {
    ESP_LOGE(TAG, "Cannot allocate image buffers or pixel task");
    mark_failed();
    return;
  }
  this->frame_queue_   = xQueueCreate(FRAME_QUEUE_DEPTH, sizeof(PendingFrame));
  this->stream_mutex_  = xSemaphoreCreateMutex();
  this->connect_event_ = xEventGroupCreate();

  if (this->frame_queue_ == nullptr || this->stream_mutex_ == nullptr || this->connect_event_ == nullptr) {
    ESP_LOGE(TAG, "Impossible d'allouer les primitives RTOS");
    this->mark_failed();
    return;
  }


  // --- Configuration du driver USB host ------------------------------------
  usb_host_config_t host_cfg = {};
  host_cfg.skip_phy_setup = false;
  host_cfg.intr_flags     = ESP_INTR_FLAG_LOWMED;


#if CONFIG_IDF_TARGET_ESP32P4
  // Sur P4 : la sélection du PHY HS vs FS se fait via sdkconfig
  // (CONFIG_USB_HOST_HW_INTERFACE_SELECT_HS) plutôt que par code.
  // Le champ 'port' ou 'peripheral_map' de usb_host_config_t n'existe
  // pas de manière stable avant IDF 5.5 — on laisse le driver utiliser
  // le PHY configuré par Kconfig (HS par défaut avec notre sdkconfig_options).
  ESP_LOGI(TAG, "ESP32-P4 : USB host (PHY sélectionné via sdkconfig)");
#else
  ESP_LOGI(TAG, "ESP32-S3 : PHY USB Full-Speed (GPIO19/20)");
#endif

  esp_err_t err = usb_host_install(&host_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "usb_host_install: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }

  // --- Tâche événements USB lib -------------------------------------------
  if (xTaskCreatePinnedToCore(
          UsbUvcCamera::usb_lib_task_, "usbuvc_custom_lib",
          USB_LIB_TASK_STACK, nullptr,
          USB_LIB_TASK_PRIO, &this->usb_lib_task_handle_,
          USB_LIB_CORE) != pdTRUE) {
    ESP_LOGE(TAG, "Impossible de créer la tâche USB lib");
    this->mark_failed();
    return;
  }

  // Hold a separate reference to each camera to receive DEV_GONE even
  // when the UVC driver has no active stream on that device.
  if (control_) {
    usb_host_client_config_t config{};
    config.max_num_event_msg = 12;
    config.async.callback_arg = this;
    config.async.client_event_callback = [](const usb_host_client_event_msg_t *msg, void *arg) {
      if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE)
        static_cast<UsbUvcCamera *>(arg)->unplug_(msg->dev_gone.dev_hdl);
    };
    if (usb_host_client_register(&config, &observer_) != ESP_OK) {
      mark_failed();
      return;
    }
  }

  // --- Installation du driver UVC host ------------------------------------
  const uvc_host_driver_config_t uvc_drv_cfg = {
      .driver_task_stack_size = UVC_CONNECT_TASK_STACK,
      .driver_task_priority   = USB_LIB_TASK_PRIO + 1,
      .xCoreID                = USB_LIB_CORE,
      .create_background_task = true,
      .event_cb               = uvc_driver_event_callback,
      .user_ctx               = this,
  };
  err = uvc_host_install(&uvc_drv_cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "uvc_host_install: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }

  // Devices already enumerated before the UVC client registered may
  // never generate a new arrival event.
  if (observer_) {
    uint8_t addresses[16];
    int count = 0;
    if (usb_host_device_addr_list_fill(sizeof(addresses), addresses, &count) == ESP_OK) {
      for (int i = 0; i < count; ++i)
        discover_(addresses[i], 0xff);
    }
  }

  // --- Tâche connexion / reconnexion UVC -----------------------------------
  if (xTaskCreatePinnedToCore(
          UsbUvcCamera::uvc_connect_task_, "usbuvc_custom_conn",
          UVC_CONNECT_TASK_STACK, this,
          UVC_TASK_PRIO, &this->uvc_task_handle_,
          UVC_CONNECT_CORE) != pdTRUE) {
    ESP_LOGE(TAG, "Impossible de créer la tâche UVC connect");
    this->mark_failed();
    return;
  }

  ESP_LOGI(TAG, "USB UVC camera setup OK "
#if CONFIG_IDF_TARGET_ESP32P4
      "(ESP32-P4, USB HS, prio=%d/%d, stack=%d/%d)",
#else
      "(ESP32-S3, USB FS, prio=%d/%d, stack=%d/%d)",
#endif
      (int)USB_LIB_TASK_PRIO, (int)UVC_TASK_PRIO,
      (int)USB_LIB_TASK_STACK, (int)UVC_CONNECT_TASK_STACK);
}

// ---------------------------------------------------------------------------
void UsbUvcCamera::dump_config() {
  ESP_LOGCONFIG(TAG,
      "USB UVC Camera:\n"
      "  Cible           : %s\n"
      "  Name            : %s\n"
      "  USB VID:PID     : 0x%04X:0x%04X  stream_idx=%u\n"
      "  Resolution      : %ux%u @ %u fps\n"
      "  Max interval    : %lu ms\n"
      "  Idle interval   : %lu ms\n"
      "  Frame buffers   : %u   URBs: %u x %lu B\n"
      "  Task USB lib    : prio=%u  stack=%u B\n"
      "  Task UVC conn   : prio=%u  stack=%u B\n"
      "  Downsampling    : 1 frame / %u",
#if CONFIG_IDF_TARGET_ESP32P4
      "ESP32-P4 (USB HS)",
#elif CONFIG_IDF_TARGET_ESP32S31
      "ESP32-S31 (USB HS)",
#elif CONFIG_IDF_TARGET_ESP32S3
      "ESP32-S3 (USB FS)",
#else
      "ESP32 (USB FS)",
#endif
      LOG_STR_ARG(camera_log_name(this, 0)),
      (unsigned)this->vid_, (unsigned)this->pid_, (unsigned)this->uvc_stream_index_,
      this->width_, this->height_, this->fps_,
      (unsigned long)this->intervals_[mode_.load()],
      (unsigned long)this->idle_update_interval_,
      this->frame_buffer_count_,
      this->urb_count_, (unsigned long)this->urb_size_,
      (unsigned)USB_LIB_TASK_PRIO,  (unsigned)USB_LIB_TASK_STACK,
      (unsigned)UVC_TASK_PRIO,       (unsigned)UVC_CONNECT_TASK_STACK,
      (unsigned)this->downsampling_factor_);

  if (this->is_failed())
    ESP_LOGE(TAG, "  Setup FAILED");
}

// ---------------------------------------------------------------------------
void UsbUvcCamera::discover_(uint8_t address, uint8_t stream) {
  if (addresses_[0] == address || addresses_[1] == address) return;
  usb_device_handle_t device{};
  if (usb_host_device_open(observer_, address, &device) != ESP_OK) return;
  const usb_device_desc_t *desc{};
  if (usb_host_get_device_descriptor(device, &desc) == ESP_OK) {
    for (int i = 0; i < 2; ++i) {
      const auto &slot = sources_[i];
      if (devices_[i] || (stream != 0xff && slot.stream != stream) || (slot.address && slot.address != address) ||
          (slot.vid && slot.vid != desc->idVendor) || (slot.pid && slot.pid != desc->idProduct))
        continue;
      if (stream == 0xff) {
        const usb_config_desc_t *config{};
        if (usb_host_get_active_config_descriptor(device, &config) != ESP_OK) continue;
        const auto *bytes = reinterpret_cast<const uint8_t *>(config);
        unsigned controls = 0;
        for (size_t pos = 0; pos + 2 <= config->wTotalLength;) {
          const auto *entry = bytes + pos;
          if (entry[0] < 2 || pos + entry[0] > config->wTotalLength) break;
          // Interface descriptor, alternate zero, VideoControl class/subclass.
          if (entry[1] == 4 && entry[0] >= 9 && entry[3] == 0 && entry[5] == 14 && entry[6] == 1)
            ++controls;
          pos += entry[0];
        }
        if (controls <= slot.stream) continue;
      }
      devices_[i] = device;
      addresses_[i] = address;
      ESP_LOGI(TAG, "Camera %c attached at USB address %u", 'A' + i, address);
      if (!addresses_[desired_]) desired_ = i;
      xEventGroupSetBits(connect_event_, EVT_DEVICE_CONNECTED);
      return;
    }
  }
  usb_host_device_close(observer_, device);
}

void UsbUvcCamera::unplug_(usb_device_handle_t device) {
  for (int i = 0; i < 2; ++i) {
    if (devices_[i] != device) continue;
    addresses_[i] = 0;
    devices_[i] = nullptr;
    usb_host_device_close(observer_, device);
    ESP_LOGI(TAG, "Camera %c detached", 'A' + i);
    if (desired_ == i) {
      desired_ = addresses_[1 - i] ? 1 - i : 0;
      discard_ = true;
      switching_ = false;
#ifndef USE_UVC_LOCAL_PREVIEW
      server_->reset_client();
#endif
      if (!addresses_[desired_]) {
        confirmed_ = 0;
        control_->publish_state(false);
      }
    }
    return;
  }
}

void UsbUvcCamera::choose(bool b) {
  if (observer_) usb_host_client_handle_events(observer_, 0);
  if (!observer_ || switching_ || !addresses_[b] || b == confirmed_ || !dev_connected_) {
    control_->publish_state(confirmed_);
    return;
  }
  switching_ = true;
  desired_ = b;
  discard_ = true;
#ifndef USE_UVC_LOCAL_PREVIEW
  server_->reset_client();
#endif
}

void UsbUvcCamera::rollback_() {
  if (!switching_) return;
  switching_ = false;
  if (addresses_[confirmed_]) desired_ = confirmed_.load();
  control_->publish_state(confirmed_);
  ESP_LOGW(TAG, "Source switch failed, restoring camera %c", 'A' + desired_.load());
}

#ifndef USE_UVC_LOCAL_PREVIEW
void UsbUvcCamera::log_rates_(uint32_t now) {
  const unsigned mode = mode_.load();
  const unsigned source = active_.load();
  const int key = hardware_running_ && !disconnected_stream_.load() ? int(source * 3 + mode) : -1;
  if (key < 0 && window_key_ < 0) return;
  const uint32_t elapsed = now - window_start_;
  if (key == window_key_ && elapsed < 5000) return;
  const uint32_t input = usb_frames_.exchange(0);
  const uint32_t sent = server_->sent_frames();
  if (key == window_key_) {
    const float rate = 1000.0f / elapsed;
    static const char *const names[] = {"480x320 Color", "126x126 Color", "400x300 B&W Dither"};
    ESP_LOGI(TAG, "Camera %c %s | FPS target=%.1f USB=%.1f processed=%.1f JPEG=%.1f TCP1bit=%.1f",
             'A' + source, names[mode], targets_[mode], input * rate, processed_ * rate,
             published_ * rate, (sent - sent_base_) * rate);
    if (mode != 0) {
      const float ms = processed_ ? 0.001f / processed_ : 0;
      ESP_LOGI(TAG, "avg ms decode=%.1f pixels=%.1f encode=%.1f | internal free=%u min=%u",
               decode_total_ * ms, pixel_total_ * ms, encode_total_ * ms,
               (unsigned) heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
               (unsigned) heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
  }
  window_key_ = key;
  window_start_ = now;
  sent_base_ = sent;
  decode_total_ = pixel_total_ = encode_total_ = 0;
  processed_ = published_ = 0;
}
#endif

void UsbUvcCamera::loop() {
  if (!frame_queue_) return;
  const uint32_t now = App.get_loop_component_start_time();

  if (observer_) {
    usb_host_client_handle_events(observer_, 0);
    if (dev_connected_ && active_ == desired_ && !disconnected_stream_.load()) {
      // After unplugging the selected camera, an idle fallback has no first frame.
      // Synchronize HA when its handle opens, without waking the remaining camera.
      const bool idle_fallback = idle_timeout_ms_ && !switching_ && !hardware_running_ &&
                                 !has_requested_image_() && confirmed_.load() != active_.load();
      if (first_frame_.exchange(false) || idle_fallback) {
        confirmed_ = active_.load();
        switching_ = false;
        control_->publish_state(confirmed_);
      } else if (switching_ && hardware_running_ && millis() - started_ >= connect_timeout_ms_) {
        rollback_();
      }
    }
  }

#ifndef USE_UVC_LOCAL_PREVIEW
  log_rates_(now);
#endif
  // Driver callbacks only signal disconnect. All image ownership changes stay
  // on the main loop; HTTP readers may still hold the last driver buffer.
  if (job_) {
    if (!done_.load()) return;
    uvc_host_frame_return(uvc_stream_, const_cast<uvc_host_frame_t *>(job_));
    job_ = nullptr;
    auto &result = processor_;
    if (!discard_ && !disconnected_stream_.load() && result.valid) {
#ifdef USE_UVC_LOCAL_PREVIEW
      if (observer_ && !received_.exchange(true)) first_frame_ = true;
      if (on_rgb) on_rgb(result.output);
#else
      ++processed_;
      decode_total_ += result.decode_us;
      pixel_total_ += result.pixel_us;
      encode_total_ += result.encode_us;
      if (result.mono) server_->submit(result.packed);
      if (result.length > 0) {
        uint8_t mask = single_requesters_.exchange(0) | stream_requesters_;
        current_image_ = std::make_shared<UsbUvcImage>(result.jpeg, result.length, mask);
        notify_image_();
      }
#endif
    }
    if (!discard_ && result.valid) {
      ESP_LOGV(TAG, "decode=%u us, pixels=%u us, encode=%u us, JPEG=%d B",
               result.decode_us, result.pixel_us, result.encode_us, result.length);
    }
    if (!discard_ && (!result.valid || (result.encode && result.length <= 0)))
      ESP_LOGW(TAG, "JPEG processing failed");

  }
  if (dev_connected_ && desired_ != active_ && !disconnected_stream_.load()) {
    if (hardware_running_) action_stop_stream();
    disconnected_stream_ = uvc_stream_;
  }
  auto disconnected = this->disconnected_stream_.load();
  if (disconnected != nullptr) {
    PendingFrame stale{};
    while (xQueueReceive(this->frame_queue_, &stale, 0) == pdTRUE) {
      if (stale.frame != nullptr)
        uvc_host_frame_return(disconnected, const_cast<uvc_host_frame_t *>(stale.frame));
    }
    if (!this->can_release_image_())
      return;
    this->current_image_.reset();
    xSemaphoreTake(this->stream_mutex_, portMAX_DELAY);
    const esp_err_t err = uvc_host_stream_close(disconnected);
    if (err == ESP_OK) {
      this->uvc_stream_ = nullptr;
      this->hardware_running_ = false;
      this->disconnected_stream_ = nullptr;
      this->dev_connected_ = false;
      xEventGroupSetBits(connect_event_, EVT_DEVICE_CONNECTED);
    }
    xSemaphoreGive(this->stream_mutex_);
    // Do not lose the handle on failure: close may need another loop pass.
    return;
  }

  // --- Libere l'image courante si tous les readers sont termines -----------
  if (this->can_release_image_())
    this->current_image_.reset();

#ifndef USE_UVC_LOCAL_PREVIEW
  if (!idle_timeout_ms_ && dev_connected_ && mode_ == 2 && server_->connected() && !hardware_running_)
    action_start_stream();
#endif

  // --- Idle heartbeat -------------------------------------------------------
  if (!mono_only_() && !this->has_requested_image_()) {
    if (this->idle_update_interval_ > 0 &&
        now - this->last_idle_request_ >= this->idle_update_interval_) {
      this->last_idle_request_ = now;
      this->single_requesters_ |= (1U << static_cast<uint8_t>(camera::IDLE));
    }
  }

  if (idle_timeout_ms_ && dev_connected_ && active_ == desired_ && !disconnected_stream_.load()) {
    // A source change needs one frame to confirm or roll back, even without a viewer.
    bool demand = switching_ || has_requested_image_();
#ifndef USE_UVC_LOCAL_PREVIEW
    if (mode_ == 2 && server_->connected()) demand = true;
#endif
    const uint32_t tick = millis();
    if (demand) {
      last_demand_ = tick;
      if (!hardware_running_ && (!start_failed_ || tick - started_ >= 1000))
        action_start_stream();
    } else if (hardware_running_ && tick - last_demand_ >= idle_timeout_ms_) {
      action_stop_stream();
      if (!hardware_running_) {
        ESP_LOGI(TAG, "Camera %c idle: USB video stopped", 'A' + active_.load());
      } else {
        // A failed stop may have paused transfers. Reopen instead of leaving a stale running flag.
        disconnected_stream_ = uvc_stream_;
      }
      return;
    }
  }

  // Leave the newest pending frame available until the delivery deadline.
  // The USB callback replaces it as newer frames arrive.
  if (has_requested_image_() && now - last_update_ < intervals_[mode_.load()])
    return;

  // --- Vide la queue des frames entrantes ----------------------------------
  // IMPORTANT : on depile TOUJOURS la queue pour rendre les buffers driver
  // le plus vite possible et eviter les UVC_HOST_FRAME_BUFFER_OVERFLOW.
  PendingFrame pf{nullptr};
  while (xQueueReceive(this->frame_queue_, &pf, 0) == pdTRUE) {
    if (pf.frame == nullptr || pf.frame->data_len == 0) {
      if (pf.frame) uvc_host_frame_return(this->uvc_stream_, const_cast<uvc_host_frame_t *>(pf.frame));
      continue;
    }

    // Si pas de demande active : relache et continue
    if (!this->has_requested_image_()) {
      if (pf.frame != nullptr) uvc_host_frame_return(this->uvc_stream_, const_cast<uvc_host_frame_t *>(pf.frame));
      continue;
    }

    // Image courante encore en lecture : relache et sort
    // (on repassera au prochain cycle de loop)
    if (!mono_only_() && !this->can_release_image_()) {
      if (pf.frame != nullptr) uvc_host_frame_return(this->uvc_stream_, const_cast<uvc_host_frame_t *>(pf.frame));
      break;
    }

    if (!single_requesters_ && ++downsampling_counter_ < downsampling_factor_) {
      uvc_host_frame_return(uvc_stream_, const_cast<uvc_host_frame_t *>(pf.frame));
      continue;
    }
    downsampling_counter_ = 0;
    discard_ = false;
    last_update_ = now;
    if (mode_ != 0) {
#ifndef USE_UVC_LOCAL_PREVIEW
      processor_.mono = mode_ == 2;
      processor_.encode = !mono_only_() && (single_requesters_ != 0 || stream_requesters_ != 0);
#endif
      job_ = pf.frame;
      done_ = false;
      xTaskNotifyGive(worker_);
      return;
    }
    this->dispatch_new_image_(pf);
    break;  // une seule image par cycle de loop
  }
}

// ===========================================================================
// Interface camera::Camera
// ===========================================================================

void UsbUvcCamera::request_image(camera::CameraRequester requester) {
  if (mono_only_()) return;
  this->single_requesters_ |= (1U << static_cast<uint8_t>(requester));
  if (!idle_timeout_ms_) this->defer([this]() { this->action_start_stream(); });
}

void UsbUvcCamera::start_stream(camera::CameraRequester requester) {
  const uint8_t prev = this->stream_requesters_.fetch_or(
      static_cast<uint8_t>(1U << static_cast<uint8_t>(requester)));
  if (prev == 0) {
    // Schedule ESPHome automations on the main loop, never the HTTP task.
    this->defer([this]() {
      if (!idle_timeout_ms_ && !mono_only_()) this->action_start_stream();
      this->fire_stream_start_triggers_();
      for (auto *l : this->listeners_)
        l->on_stream_start();
    });
  }
}

void UsbUvcCamera::stop_stream(camera::CameraRequester requester) {
  const uint8_t prev = this->stream_requesters_.fetch_and(
      static_cast<uint8_t>(~(1U << static_cast<uint8_t>(requester))));
  const uint8_t mask = static_cast<uint8_t>(1U << static_cast<uint8_t>(requester));
  if ((prev & mask) != 0 && (prev & ~mask) == 0) {
    // Stop only this subscription, not USB acquisition: idle and snapshot
    // requests must continue to work after the browser closes its stream.
    this->defer([this]() {
      this->fire_stream_stop_triggers_();
      for (auto *l : this->listeners_)
        l->on_stream_stop();
    });
  }
}

camera::CameraImageReader *UsbUvcCamera::create_image_reader() {
  return new UsbUvcImageReader();  // NOLINT(cppcoreguidelines-owning-memory)
}

// ===========================================================================
// Callback UVC — contexte tâche driver (pas le main loop)
// ===========================================================================

bool UsbUvcCamera::on_frame_(const uvc_host_frame_t *frame) {
  if (frame->data_len == 0 || disconnected_stream_.load() || desired_ != active_)
    return true;  // return immediately, nothing to do

#ifdef USE_UVC_LOCAL_PREVIEW
  // With the display off there is no decoder consumer to confirm a switch.
  if (observer_ && !has_requested_image_() && !received_.exchange(true)) {
#else
  usb_frames_.fetch_add(1, std::memory_order_relaxed);
  if (observer_ && !received_.exchange(true)) {
#endif
    first_frame_ = true;
    App.wake_loop_threadsafe();
  }
  if (!this->has_requested_image_()) {
    return true;  // nobody wants a frame, return to driver
  }

  // Zero-copy: enqueue the driver frame pointer directly
  // We return FALSE to keep ownership of the buffer
  // loop() will call uvc_host_frame_return() after dispatch
  PendingFrame pf{frame};
  PendingFrame stale{};
  if (xQueueReceive(frame_queue_, &stale, 0) == pdTRUE)
    uvc_host_frame_return(uvc_stream_, const_cast<uvc_host_frame_t *>(stale.frame));
  if (xQueueSendToBack(this->frame_queue_, &pf, 0) != pdPASS) {
    return true;
  }

  App.wake_loop_threadsafe();
  return false;  // we keep the buffer until loop() returns it
}

void UsbUvcCamera::on_stream_event_(const uvc_host_stream_event_data_t *event) {
  switch (event->type) {
    case UVC_HOST_TRANSFER_ERROR:
      ESP_LOGE(TAG, "Erreur transfert USB: %d", event->transfer_error.error);
      break;

    case UVC_HOST_DEVICE_DISCONNECTED:
      ESP_LOGI(TAG, "Camera USB deconnectee");
      this->disconnected_stream_ = event->device_disconnected.stream_hdl;
      App.wake_loop_threadsafe();
      break;

    case UVC_HOST_FRAME_BUFFER_OVERFLOW:
      ESP_LOGW(TAG, "UVC frame buffer overflow");
      break;

    case UVC_HOST_FRAME_BUFFER_UNDERFLOW:
      ESP_LOGW(TAG, "UVC frame buffer underflow");
      break;

    default:
      ESP_LOGV(TAG, "Événement UVC: %d", (int)event->type);
      break;
  }
}

// ===========================================================================
// Helpers internes
// ===========================================================================

void UsbUvcCamera::dispatch_new_image_(PendingFrame &pf) {
  // Consume requests before notifying listeners; new concurrent requests survive.
  const uint8_t req_mask = this->single_requesters_.exchange(0) | this->stream_requesters_;
  // Zero-copy: UsbUvcImage holds driver frame, returns it on destruction
  this->current_image_ = std::make_shared<UsbUvcImage>(
      pf.frame, req_mask, this->uvc_stream_);

  notify_image_();
}

void UsbUvcCamera::notify_image_() {
#ifndef USE_UVC_LOCAL_PREVIEW
  ++published_;
#endif
  for (auto *listener : this->listeners_)
    listener->on_camera_image(this->current_image_);

  UsbUvcCameraImageData img_data;
  img_data.data   = current_image_->get_data_buffer();
  img_data.length = current_image_->get_data_length();
  for (auto *t : this->image_triggers_)
    t->trigger(img_data);

}

void UsbUvcCamera::fire_stream_start_triggers_() {
  for (auto *t : this->stream_start_triggers_)
    t->trigger();
}

void UsbUvcCamera::fire_stream_stop_triggers_() {
  for (auto *t : this->stream_stop_triggers_)
    t->trigger();
}

// ===========================================================================
// Actions YAML
// ===========================================================================


void UsbUvcCamera::on_driver_event_(const uvc_host_driver_event_data_t *event) {
  if (event->type == UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) {
    if (observer_) {
      const auto info = event->device_connected;
      defer([this, info]() { discover_(info.dev_addr, info.uvc_stream_index); });
      return;
    }
    ESP_LOGI(TAG, "UVC address %u", event->device_connected.dev_addr);
    xEventGroupSetBits(connect_event_, EVT_DEVICE_CONNECTED);
  }
}

void UsbUvcCamera::action_start_stream() {
  ESP_LOGD(TAG, "action: start_stream");
  xSemaphoreTake(this->stream_mutex_, portMAX_DELAY);
  if (this->uvc_stream_ != nullptr && this->disconnected_stream_.load() == nullptr) {
    if (this->hardware_running_) {
      xSemaphoreGive(this->stream_mutex_);
      return;
    }
    last_demand_ = started_ = millis();
    const esp_err_t err = uvc_host_stream_start(this->uvc_stream_);
    this->hardware_running_ = (err == ESP_OK || err == ESP_ERR_INVALID_STATE);
    start_failed_ = !hardware_running_;
    if (idle_timeout_ms_ && hardware_running_)
      ESP_LOGI(TAG, "Camera %c: USB video started", 'A' + active_.load());
    // INVALID_STATE is the driver's documented "already running" result.
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
      ESP_LOGE(TAG, "Stream start failed: %s", esp_err_to_name(err));
  } else {
    ESP_LOGW(TAG, "action_start_stream: pas de stream ouvert");
  }
  xSemaphoreGive(this->stream_mutex_);
  if (!hardware_running_ && switching_) rollback_();
}

void UsbUvcCamera::action_stop_stream() {
  ESP_LOGI(TAG, "action: stop_stream");
  xSemaphoreTake(this->stream_mutex_, portMAX_DELAY);
  if (this->uvc_stream_ != nullptr) {
    const esp_err_t err = uvc_host_stream_stop(this->uvc_stream_);
    if (err == ESP_OK)
      this->hardware_running_ = false;
    else
      ESP_LOGE(TAG, "Stream stop failed: %s", esp_err_to_name(err));
  } else {
    ESP_LOGW(TAG, "action_stop_stream: pas de stream ouvert");
  }
  xSemaphoreGive(this->stream_mutex_);
}

// ===========================================================================
// Tâches RTOS
// ===========================================================================

void UsbUvcCamera::usb_lib_task_(void * /*pv*/) {
  while (true) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS)
      usb_host_device_free_all();
  }
}

void UsbUvcCamera::uvc_connect_task_(void *pv) {
  auto *self = static_cast<UsbUvcCamera *>(pv);

  uvc_host_stream_config_t cfg = {};
  cfg.event_cb  = uvc_stream_callback;
  cfg.frame_cb  = uvc_frame_callback;
  cfg.user_ctx  = self;

  cfg.vs_format.h_res  = self->width_;
  cfg.vs_format.v_res  = self->height_;
  cfg.vs_format.fps    = static_cast<float>(self->fps_);
  cfg.vs_format.format = UVC_VS_FORMAT_MJPEG;

  cfg.advanced.frame_size              = self->frame_size_max_;
  cfg.advanced.number_of_frame_buffers = self->frame_buffer_count_;
  cfg.advanced.number_of_urbs          = self->urb_count_;
  cfg.advanced.urb_size                = self->urb_size_;
  cfg.advanced.frame_heap_caps         = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

  while (true) {
    xEventGroupWaitBits(self->connect_event_, EVT_DEVICE_CONNECTED, pdTRUE, pdFALSE, pdMS_TO_TICKS(500));
    self->active_ = self->desired_.load();
    const auto &source = self->sources_[self->active_];
    cfg.usb.vid = source.vid;
    cfg.usb.pid = source.pid;
    cfg.usb.uvc_stream_index = source.stream;
    cfg.usb.dev_addr = self->observer_ ? self->addresses_[self->active_].load() : source.address;
    if (self->observer_ && !cfg.usb.dev_addr) continue;
    uvc_host_stream_hdl_t hdl = nullptr;
    esp_err_t err = uvc_host_stream_open(
        &cfg, pdMS_TO_TICKS(self->connect_timeout_ms_), &hdl);

    if (err != ESP_OK) {
      ESP_LOGW(TAG, "uvc_host_stream_open: %s -- re-essai",
               esp_err_to_name(err));
      if (self->observer_) {
        const uint8_t failed = self->active_;
        self->defer([self, failed]() {
          if (self->desired_ == failed) self->rollback_();
        });
      }
      // Re-arm immediately for a quick retry
      xEventGroupSetBits(self->connect_event_, EVT_DEVICE_CONNECTED);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    xSemaphoreTake(self->stream_mutex_, portMAX_DELAY);
    self->received_ = false;
    self->first_frame_ = false;
    self->uvc_stream_    = hdl;
    xSemaphoreGive(self->stream_mutex_);
    self->dev_connected_ = true;

    if (self->start_streaming_at_init_ ||
        (!self->idle_timeout_ms_ && (self->observer_ || self->has_requested_image_()))) {
      ESP_LOGI(TAG, "Camera UVC ouverte -- demarrage du stream (auto)");
      self->defer([self]() {
        if (self->active_ == self->desired_ && self->dev_connected_) self->action_start_stream();
      });
    } else {
      ESP_LOGI(TAG, "Camera UVC ouverte -- stream en attente (start_streaming_at_init=false)");
    }

    while (self->dev_connected_)
      vTaskDelay(pdMS_TO_TICKS(500));

    ESP_LOGI(TAG, "Device deconnecte -- en attente du prochain event");
    // No vTaskDelay: the next loop iteration blocks on xEventGroupWaitBits
  }
}

}  // namespace usbuvc_custom
}  // namespace esphome

#endif  // USE_ESP32
