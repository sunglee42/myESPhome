#pragma once

#ifdef USE_ESP32

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/components/camera/camera.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include "usb/usb_host.h"
#include "usb/uvc_host.h"

#include <memory>
#include "processor.h"
#ifndef USE_UVC_LOCAL_PREVIEW
#include "esphome/components/binary_image_server/binary_image_server.h"
#endif
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include <vector>
#include <atomic>

namespace esphome {
namespace usbuvc_custom {

// ---------------------------------------------------------------------------
// Struct exposé aux automations on_image
// ---------------------------------------------------------------------------
struct UsbUvcCameraImageData {
  uint8_t *data{nullptr};
  size_t   length{0};
};

// ---------------------------------------------------------------------------
// Forward declarations
// ---------------------------------------------------------------------------
class UsbUvcCamera;

// ---------------------------------------------------------------------------
// UsbUvcImage : driver or processor frame
// ---------------------------------------------------------------------------
class UsbUvcImage : public camera::CameraImage {
 public:
  // Zero-copy: wraps driver frame buffer directly
  UsbUvcImage(const uvc_host_frame_t *frame, uint8_t requesters,
              uvc_host_stream_hdl_t stream_hdl);
  // Borrow processor storage until the last reader releases the image.
  UsbUvcImage(uint8_t *data, size_t len, uint8_t requesters);
  ~UsbUvcImage() override;

  uint8_t *get_data_buffer() override { return this->data_; }
  size_t   get_data_length()  override { return this->len_; }
  bool     was_requested_by(camera::CameraRequester requester) const override;

 protected:
  uint8_t *data_{nullptr};
  size_t   len_{0};
  uint8_t  requesters_{0};
  const uvc_host_frame_t   *driver_frame_{nullptr};  // non-null = zero-copy mode
  uvc_host_stream_hdl_t     stream_hdl_{nullptr};
};

// ---------------------------------------------------------------------------
// UsbUvcImageReader : lecteur séquentiel utilisé par le serveur API natif
// ---------------------------------------------------------------------------
class UsbUvcImageReader : public camera::CameraImageReader {
 public:
  void     set_image(std::shared_ptr<camera::CameraImage> image) override;
  size_t   available() const override;
  uint8_t *peek_data_buffer() override;
  void     consume_data(size_t consumed) override;
  void     return_image() override;

 protected:
  std::shared_ptr<UsbUvcImage> image_;
  size_t offset_{0};
};

// ---------------------------------------------------------------------------
// Triggers YAML
// ---------------------------------------------------------------------------
class UsbUvcStreamStartTrigger : public Trigger<> {
 public:
  explicit UsbUvcStreamStartTrigger(UsbUvcCamera *parent);
};
class UsbUvcStreamStopTrigger : public Trigger<> {
 public:
  explicit UsbUvcStreamStopTrigger(UsbUvcCamera *parent);
};
class UsbUvcImageTrigger : public Trigger<UsbUvcCameraImageData> {
 public:
  explicit UsbUvcImageTrigger(UsbUvcCamera *parent);
};

// ---------------------------------------------------------------------------
// Composant principal
// ---------------------------------------------------------------------------
class UsbUvcCamera : public camera::Camera {
 public:
  // ----- Cycle de vie ESPHome ---------------------------------------------
  void  setup() override;
  void  loop()  override;
  void  dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  // ----- Interface camera::Camera -----------------------------------------
  void add_listener(camera::CameraListener *listener) override {
    this->listeners_.push_back(listener);
  }
  camera::CameraImageReader *create_image_reader() override;
  void request_image(camera::CameraRequester requester) override;
  void start_stream(camera::CameraRequester requester) override;
  void stop_stream(camera::CameraRequester requester)  override;

  // ----- Setters codegen --------------------------------------------------
  void set_resolution(uint16_t w, uint16_t h) { this->width_ = w; this->height_ = h; }
  void set_fps(uint8_t fps)                   { this->fps_ = fps; }
  void set_mode_rate(unsigned index, uint32_t ms, float fps) {
    intervals_[index] = ms;
    targets_[index] = fps;
  }
  void set_idle_timeout(uint32_t ms) { idle_timeout_ms_ = ms; }
  void set_idle_update_interval(uint32_t ms)  { this->idle_update_interval_ = ms; }
  void set_frame_buffer_count(uint8_t n)      { this->frame_buffer_count_ = n; }
  void set_urb_count(uint8_t n)               { this->urb_count_ = n; }
  void set_urb_size(uint32_t sz)              { this->urb_size_ = sz; }
  void set_frame_size_max(uint32_t sz)        { this->frame_size_max_ = sz; }
  void set_start_streaming_at_init(bool v)    { this->start_streaming_at_init_ = v; }
  void set_downsampling_factor(uint8_t f)     { this->downsampling_factor_ = (f < 1) ? 1 : f; }
  void set_connect_timeout(uint32_t ms)        { this->connect_timeout_ms_ = (ms < 100) ? 100 : ms; }
  uint8_t get_downsampling_factor() const     { return this->downsampling_factor_; }

  // ----- Actions YAML -----------------------------------------------------
  void action_start_stream();
  void action_stop_stream();

  // ----- Enregistrement triggers ------------------------------------------
  void add_stream_start_trigger(UsbUvcStreamStartTrigger *t) { this->stream_start_triggers_.push_back(t); }
  void add_stream_stop_trigger (UsbUvcStreamStopTrigger  *t) { this->stream_stop_triggers_.push_back(t); }
  void add_image_trigger       (UsbUvcImageTrigger       *t) { this->image_triggers_.push_back(t); }

  // ----- Callbacks RTOS ---------------------------------------------------
  bool on_frame_(const uvc_host_frame_t *frame);
  void on_stream_event_(const uvc_host_stream_event_data_t *event);
  void on_driver_event_(const uvc_host_driver_event_data_t *event);

 protected:
  struct CameraConfig {
    uint16_t vid, pid;
    uint8_t stream, address;
  } sources_[2]{};
  std::atomic<uint8_t> desired_{0}, active_{0}, mode_{0};
#ifndef USE_UVC_LOCAL_PREVIEW
  binary_image_server::Server *server_{};
#endif
  switch_::Switch *control_{};
  usb_host_client_handle_t observer_{};
  usb_device_handle_t devices_[2]{};
  std::atomic<uint8_t> addresses_[2]{};
  std::atomic<bool> first_frame_{false}, received_{false};
  std::atomic<uint8_t> confirmed_{0};
  bool switching_{false};
  uint32_t started_{0};
  void discover_(uint8_t address, uint8_t stream);
  void unplug_(usb_device_handle_t device);
  void rollback_();
  Processor processor_{};
  TaskHandle_t worker_{};
  const uvc_host_frame_t *job_{};
  std::atomic<bool> done_{false};
  bool discard_{false};
  void notify_image_();
 public:
  bool camera_b_present() const { return addresses_[1].load() != 0; }
#ifdef USE_UVC_LOCAL_PREVIEW
  void start_host();
  void (*on_rgb)(uint8_t *) = nullptr;
#else
  void configure(image_dither::Dither *dither, binary_image_server::Server *server, uint8_t quality, bool mono_jpeg) {
    server_ = server;
    processor_.dither = dither;
    processor_.quality = quality;
    processor_.mono_jpeg = mono_jpeg;
  }
#endif
  void set_source(int i, uint16_t vid, uint16_t pid, uint8_t stream, uint8_t address) {
    sources_[i] = {vid, pid, stream, address};
    if (!i) {
      vid_ = vid;
      pid_ = pid;
      uvc_stream_index_ = stream;
    }
  }
  void attach_switch(switch_::Switch *control) { control_ = control; }
  void choose(bool b);
  void set_mode(uint8_t mode) {
    if (mode_.exchange(mode) != mode) {
      discard_ = true;
#ifndef USE_UVC_LOCAL_PREVIEW
      if (mono_only_()) single_requesters_ = 0;
      if (server_) server_->reset_client();
#endif
    }
  }
 protected:
  // --- Configuration -------------------------------------------------------
  uint16_t vid_{0};
  uint16_t pid_{0};
  uint8_t  uvc_stream_index_{0};
  uint16_t width_{640};
  uint16_t height_{480};
  uint8_t  fps_{15};
  uint32_t intervals_[3]{100, 100, 100};
  float targets_[3]{10, 10, 10};
#ifndef USE_UVC_LOCAL_PREVIEW
  void log_rates_(uint32_t now);
  std::atomic<uint32_t> usb_frames_{0};
  uint32_t processed_{0}, published_{0}, window_start_{0}, sent_base_{0};
  uint32_t decode_total_{0}, pixel_total_{0}, encode_total_{0};
  int window_key_{-1};
#endif
  uint32_t idle_timeout_ms_{0};  // Zero preserves legacy continuous acquisition.
  uint32_t last_demand_{0};
  bool start_failed_{false};
  uint32_t idle_update_interval_{10000};
  uint8_t  frame_buffer_count_{3};
  uint8_t  urb_count_{3};
  uint32_t urb_size_{10240};
  uint32_t frame_size_max_{0};
  bool start_streaming_at_init_{true};
  uint8_t downsampling_factor_{1};
  uint32_t connect_timeout_ms_{5000};  // timeout uvc_host_stream_open en ms
  uint8_t downsampling_counter_{0};

  // --- Runtime -------------------------------------------------------------
  uvc_host_stream_hdl_t uvc_stream_{nullptr};
  std::atomic<bool> dev_connected_{false};
  bool hardware_running_{false};  // protected by stream_mutex_
  std::atomic<uvc_host_stream_hdl_t> disconnected_stream_{nullptr};
  // Event-driven connection: on_driver_event_ signals this group
  // instead of polling in uvc_connect_task_
  EventGroupHandle_t connect_event_{nullptr};
  static constexpr EventBits_t EVT_DEVICE_CONNECTED = BIT0;

  std::atomic<uint8_t> single_requesters_{0};
  std::atomic<uint8_t> stream_requesters_{0};

  uint32_t last_update_{0};
  uint32_t last_idle_request_{0};

  std::shared_ptr<UsbUvcImage> current_image_;

  // Zero-copy: holds the driver frame pointer directly
  // on_frame_() returns false to keep ownership
  // loop() calls uvc_host_frame_return() after dispatch
  struct PendingFrame {
    const uvc_host_frame_t *frame;  // driver-owned buffer
  };
  QueueHandle_t     frame_queue_{nullptr};
  SemaphoreHandle_t stream_mutex_{nullptr};

  // --- Entités liées -------------------------------------------------------

  std::vector<camera::CameraListener *> listeners_;

  // --- Tâches RTOS ---------------------------------------------------------
  TaskHandle_t usb_lib_task_handle_{nullptr};
  TaskHandle_t uvc_task_handle_{nullptr};

  // --- Helpers internes ----------------------------------------------------
  bool mono_only_() const {
#ifdef USE_UVC_LOCAL_PREVIEW
    return false;
#else
    return mode_ == 2 && !processor_.mono_jpeg;
#endif
  }
  bool has_requested_image_() const {
#ifndef USE_UVC_LOCAL_PREVIEW
    if (mode_ == 2 && (server_->connected() || mono_only_())) return server_->connected();
#endif
    return single_requesters_ != 0 || stream_requesters_ != 0;
  }
  bool can_release_image_() const {
    return !this->current_image_ || this->current_image_.use_count() == 1;
  }

  void dispatch_new_image_(PendingFrame &pf);
  void fire_stream_start_triggers_();
  void fire_stream_stop_triggers_();

  static void usb_lib_task_(void *pv);
  static void uvc_connect_task_(void *pv);

  // --- Listes triggers -----------------------------------------------------
  std::vector<UsbUvcStreamStartTrigger *> stream_start_triggers_;
  std::vector<UsbUvcStreamStopTrigger  *> stream_stop_triggers_;
  std::vector<UsbUvcImageTrigger       *> image_triggers_;
};

// ---------------------------------------------------------------------------
class OutputMode : public select::Select {
 public:
  void configure(UsbUvcCamera *camera, size_t index) {
    camera_ = camera;
    control(index);
  }
 protected:
  void control(size_t index) override {
    camera_->set_mode(index);
    publish_state(index);
  }
  UsbUvcCamera *camera_{};
};

class Source : public switch_::Switch {
 public:
  void set_camera(UsbUvcCamera *camera) {
    camera_ = camera;
    camera->attach_switch(this);
    publish_state(false);
  }
 protected:
  void write_state(bool value) override {
    camera_->choose(value);
  }
  UsbUvcCamera *camera_{};
};

// Actions usbuvc_custom.start_stream / usbuvc_custom.stop_stream
// ---------------------------------------------------------------------------
template<typename... Ts>
class UsbUvcStartStreamAction : public Action<Ts...>, public Parented<UsbUvcCamera> {
 public:
  void play(const Ts &...x) override { this->parent_->action_start_stream(); }
};

template<typename... Ts>
class UsbUvcStopStreamAction : public Action<Ts...>, public Parented<UsbUvcCamera> {
 public:
  void play(const Ts &...x) override { this->parent_->action_stop_stream(); }
};

}  // namespace usbuvc_custom
}  // namespace esphome

#endif  // USE_ESP32
