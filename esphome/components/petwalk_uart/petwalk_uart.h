#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/time.h"

namespace esphome::petwalk_uart {

class PetwalkUart : public Component, public uart::UARTDevice {
 public:
  void loop() override;
  void request_position(bool open);
  void request_toggle();
  void request_mode(bool enabled);
  void request_feature(uint32_t mask, bool set);
  void request_parameter(size_t index, float value);
  void request_schedule(size_t index, const ESPTime &time);
  void request_clock(const ESPTime &time);
  template<typename Callback> void add_on_feature_mask_change_callback(Callback &&callback) {
    this->feature_mask_callbacks_.add(std::forward<Callback>(callback));
  }

  bool online() const;
  int position() const;
  const char *position_text() const;
  std::optional<bool> mode_enabled() const;
  std::string features_text() const;
  float parameter(size_t index) const;
  std::optional<ESPTime> schedule_value(size_t index) const;
  const std::string &bootloader_version() const { return this->bootloader_version_; }
  const std::string &firmware_version() const { return this->firmware_version_; }
  const char *opening_trigger() const { return this->opening_trigger_; }
  std::string opening_code() const;
  std::string rfid_slot() const;
  const char *movement_status() const { return this->movement_status_; }
  const char *setting_status() const { return this->setting_status_; }
  uint32_t errors() const { return this->errors_; }

 protected:
  enum class Request : uint8_t {
    BOOTLOADER = 0x00,
    FIRMWARE = 0x01,
    CLOCK = 0x24,
    POSITION = 0x44,
    TOGGLE = 0x51,
    RFID_SLOT = 0x56,
    FEATURES = 0x6D,
    SET_FEATURE = 0x6F,
    CLEAR_FEATURE = 0x70,
    MODE = 0x71,
    OPENING_CODE = 0x74,
    WRITE_PARAMETER = 0xA8,
    PARAMETER = 0xA9,
  };
  enum class Move { IDLE, QUEUE_CHECK, CHECK_POSITION, SEND_TOGGLE, VERIFY };
  enum class SettingPhase { CHECK_POSITION, READ, WRITE, VERIFY };
  struct SettingChange {
    Request read;
    uint32_t selector;
    uint32_t target;
    SettingPhase phase;
    uint32_t started_at;
    uint32_t checked_at{0};
    uint32_t last_verify_at{0};
    bool acknowledged{false};
  };
  struct Sample {
    std::optional<uint32_t> value;
    uint32_t received_at{0};
    bool fresh(uint32_t now, uint32_t max_age) const {
      return this->value.has_value() && now - this->received_at <= max_age;
    }
  };

  void start_request_(Request request, uint32_t now, std::optional<uint32_t> argument = {},
                      std::optional<uint32_t> data = {});
  void receive_byte_(uint8_t byte, uint32_t now);
  void fail_request_(uint32_t now);
  void finish_request_(uint32_t now);
  void update_position_(uint32_t value, uint32_t now);
  void queue_movement_(std::optional<uint32_t> target_position);
  void update_feature_mask_(std::optional<uint32_t> feature_mask, uint32_t now);
  void poll_(uint32_t now);
  void queue_setting_(Request read, uint32_t selector, uint32_t target, SettingPhase phase);
  bool poll_setting_(uint32_t now);
  bool matches_setting_read_(Request request) const;
  Request setting_write_command_() const;
  void process_setting_reply_(Request request, uint32_t value, uint32_t now);
  void finish_setting_(const char *status);
  std::string decode_version_() const;
  std::optional<uint32_t> parameter_value_(size_t index) const;

  std::optional<Request> request_;
  std::optional<uint32_t> argument_;
  // The protocol uses an unsigned byte for payload length.
  std::array<uint8_t, 255 + 3> response_{};
  size_t received_{0};
  uint32_t started_at_{0};
  uint32_t last_activity_{0};
  uint32_t quiet_ms_{10};
  uint32_t errors_{0};

  Sample position_;
  Sample mode_;
  Sample features_;
  LazyCallbackManager<void(std::optional<uint32_t>)> feature_mask_callbacks_;
  std::array<Sample, 11> parameters_;
  uint32_t last_position_poll_{0};
  uint32_t last_details_poll_{0};
  size_t detail_index_{0};
  bool bootloader_requested_{false};
  bool firmware_requested_{false};
  std::string bootloader_version_;
  std::string firmware_version_;

  std::optional<Request> event_query_;
  std::optional<uint32_t> opening_code_;
  std::optional<uint32_t> rfid_slot_;
  const char *opening_trigger_{"No opening observed"};

  Move move_{Move::IDLE};
  std::optional<uint32_t> target_position_;
  uint32_t toggle_sent_at_{0};
  bool toggle_acknowledged_{false};
  const char *movement_status_{"Idle"};
  std::optional<SettingChange> setting_change_;
  const char *setting_status_{"Idle"};
};

}  // namespace esphome::petwalk_uart
