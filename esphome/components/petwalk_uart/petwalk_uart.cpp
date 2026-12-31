#include "petwalk_uart.h"

#include <cmath>
#include <cstdio>

#include "esphome/core/hal.h"

namespace esphome::petwalk_uart {

static constexpr uint32_t RESPONSE_TIMEOUT_MS = 180;
static constexpr uint32_t POSITION_POLL_MS = 1000;
static constexpr uint32_t POSITION_MAX_AGE_MS = 3000;
static constexpr uint32_t DETAILS_POLL_MS = 500;
static constexpr uint32_t DETAILS_MAX_AGE_MS = 20000;
static constexpr uint32_t MOVEMENT_CHECK_MAX_AGE_MS = 100;
static constexpr uint32_t MOVEMENT_VERIFY_POLL_MS = 500;
static constexpr uint32_t MOVEMENT_VERIFY_MS = 8000;
static constexpr uint32_t SETTING_TIMEOUT_MS = 5000;
static constexpr uint32_t SETTING_VERIFY_POLL_MS = 500;
static constexpr uint32_t MODE_POSITION_MAX_AGE_MS = 300;
static constexpr uint32_t KNOWN_FEATURE_MASK = 0xF6BF;

struct ParameterRange {
  uint16_t minimum;
  uint16_t maximum;
};
static constexpr ParameterRange PARAMETER_RANGES[] = {
    {15, 87}, {2, 99}, {0, 99}, {0, 99}, {0, 99}, {2, 99},
    {0, 1439}, {0, 1439}, {0, 1439}, {0, 1439}, {0, 4},
};

static uint8_t checksum(const uint8_t *bytes, size_t count) {
  uint8_t sum = 0;
  for (size_t index = 0; index < count; index++)
    sum += bytes[index];
  return sum;
}

bool PetwalkUart::online() const { return this->position_.fresh(millis(), POSITION_MAX_AGE_MS); }

int PetwalkUart::position() const {
  if (!this->online() || *this->position_.value > 2)
    return -1;
  return static_cast<int>(*this->position_.value);
}

const char *PetwalkUart::position_text() const {
  switch (this->position()) {
    case 0:
      return "Open";
    case 1:
      return "Closed";
    case 2:
      return "Intermediate / moving";
    default:
      return this->online() ? "Unknown position" : "No recent position reply";
  }
}

std::optional<bool> PetwalkUart::mode_enabled() const {
  if (!this->online() || !this->mode_.fresh(millis(), DETAILS_MAX_AGE_MS))
    return {};
  const uint32_t mode = *this->mode_.value;
  if (mode == UINT32_MAX || mode == 0)
    return mode == UINT32_MAX;
  return {};
}

std::string PetwalkUart::features_text() const {
  const uint32_t now = millis();
  if (!this->position_.fresh(now, POSITION_MAX_AGE_MS) || !this->features_.fresh(now, DETAILS_MAX_AGE_MS))
    return "Unavailable";
  char text[11];
  std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(*this->features_.value));
  return text;
}

std::optional<uint32_t> PetwalkUart::parameter_value_(size_t index) const {
  if (index >= this->parameters_.size() || !this->online())
    return {};
  const auto &sample = this->parameters_[index];
  return sample.fresh(millis(), DETAILS_MAX_AGE_MS) ? sample.value : std::nullopt;
}

float PetwalkUart::parameter(size_t index) const {
  const auto value = this->parameter_value_(index);
  return value ? static_cast<float>(*value) : NAN;
}

std::optional<ESPTime> PetwalkUart::schedule_value(size_t index) const {
  const auto minutes = this->parameter_value_(index);
  if (!minutes || *minutes > 1439)
    return {};
  ESPTime time{};
  time.hour = *minutes / 60;
  time.minute = *minutes % 60;
  return time;
}

std::string PetwalkUart::opening_code() const {
  return this->opening_code_ ? std::to_string(*this->opening_code_) : "Unknown";
}

std::string PetwalkUart::rfid_slot() const {
  return this->rfid_slot_ ? std::to_string(*this->rfid_slot_) : "Unknown";
}

void PetwalkUart::request_position(bool open) { this->queue_movement_(open ? 0u : 1u); }

void PetwalkUart::request_toggle() { this->queue_movement_({}); }

void PetwalkUart::queue_movement_(std::optional<uint32_t> target_position) {
  if (this->move_ != Move::IDLE)
    return;
  if (this->setting_change_) {
    this->movement_status_ = "Wait for the setting change to finish";
    return;
  }
  if (!this->online()) {
    this->movement_status_ = "Position unavailable";
    return;
  }
  this->target_position_ = target_position;
  this->move_ = Move::QUEUE_CHECK;
  this->movement_status_ = "Checking door position";
}

void PetwalkUart::request_mode(bool enabled) {
  this->queue_setting_(Request::MODE, 0, enabled ? UINT32_MAX : 0, SettingPhase::CHECK_POSITION);
}

void PetwalkUart::request_feature(uint32_t mask, bool set) {
  if (!(mask & KNOWN_FEATURE_MASK) || (mask & (mask - 1)) != 0) {
    this->setting_status_ = "Unknown feature flag";
    return;
  }
  this->queue_setting_(Request::FEATURES, mask, set ? mask : 0, SettingPhase::READ);
}

void PetwalkUart::request_parameter(size_t index, float value) {
  if (index >= std::size(PARAMETER_RANGES) || !std::isfinite(value) || std::trunc(value) != value ||
      value < PARAMETER_RANGES[index].minimum || value > PARAMETER_RANGES[index].maximum) {
    this->setting_status_ = "Setting value out of range";
    return;
  }
  this->queue_setting_(Request::PARAMETER, index, static_cast<uint32_t>(value), SettingPhase::READ);
}

void PetwalkUart::request_schedule(size_t index, const ESPTime &time) {
  if (index < 6 || index > 9 || time.hour > 23 || time.minute > 59 || time.second != 0) {
    this->setting_status_ = "Schedule times require whole minutes";
    return;
  }
  this->request_parameter(index, time.hour * 60 + time.minute);
}

void PetwalkUart::request_clock(const ESPTime &time) {
  if (!time.is_valid() || time.second > 59) {
    this->setting_status_ = "Home Assistant time is not synchronized";
    return;
  }
  const uint32_t seconds = time.hour * 3600u + time.minute * 60u + time.second;
  this->queue_setting_(Request::CLOCK, 0, seconds, SettingPhase::WRITE);
}

void PetwalkUart::queue_setting_(Request read, uint32_t selector, uint32_t target, SettingPhase phase) {
  if (this->setting_change_) {
    this->setting_status_ = "Busy; another setting change is in progress";
    return;
  }
  const bool online = this->online();
  if (!online || this->move_ != Move::IDLE) {
    this->setting_status_ = online ? "Wait for movement to finish" : "Door UART unavailable";
    return;
  }
  this->setting_change_ = SettingChange{read, selector, target, phase, millis()};
  this->setting_status_ = read == Request::CLOCK ? "Clock update pending" : "Reading current setting";
}

void PetwalkUart::loop() {
  const uint32_t now = millis();
  if (this->request_ && now - this->started_at_ >= RESPONSE_TIMEOUT_MS)
    this->fail_request_(now);

  if (this->features_.value &&
      (!this->position_.fresh(now, POSITION_MAX_AGE_MS) || !this->features_.fresh(now, DETAILS_MAX_AGE_MS)))
    this->update_feature_mask_({}, now);

  const size_t available = this->available();
  for (size_t index = 0; index < available; index++) {
    uint8_t byte;
    if (!this->read_byte(&byte))
      break;
    this->last_activity_ = now;
    if (this->request_)
      this->receive_byte_(byte, now);
  }

  if (this->move_ == Move::VERIFY && now - this->toggle_sent_at_ >= MOVEMENT_VERIFY_MS) {
    this->move_ = Move::IDLE;
    this->movement_status_ = "Requested endpoint not confirmed";
  }

  if (this->setting_change_ && now - this->setting_change_->started_at >= SETTING_TIMEOUT_MS) {
    this->finish_setting_(this->setting_change_->phase == SettingPhase::VERIFY ? "Setting not confirmed"
                                                                             : "Setting change timed out");
  }

  if (!this->request_ && now - this->last_activity_ >= this->quiet_ms_)
    this->poll_(now);
}

void PetwalkUart::start_request_(Request request, uint32_t now, std::optional<uint32_t> argument,
                                std::optional<uint32_t> data) {
  this->request_ = request;
  this->argument_ = argument;
  this->received_ = 0;
  this->started_at_ = now;
  if (request == Request::POSITION)
    this->last_position_poll_ = now;

  uint8_t frame[11]{static_cast<uint8_t>(request), 0};
  for (const auto word : {argument, data}) {
    if (!word)
      continue;
    for (size_t index = 0; index < 4; index++)
      frame[2 + frame[1] + index] = static_cast<uint8_t>(*word >> (24 - 8 * index));
    frame[1] += 4;
  }
  const size_t body_size = frame[1] + 2;
  frame[body_size] = checksum(frame, body_size);
  this->write_array(frame, body_size + 1);
}

void PetwalkUart::receive_byte_(uint8_t byte, uint32_t now) {
  if (this->received_ == 0 && byte != static_cast<uint8_t>(*this->request_)) {
    this->fail_request_(now);
    return;
  }

  this->response_[this->received_++] = byte;
  if (this->received_ == 2) {
    const bool version = *this->request_ == Request::BOOTLOADER || *this->request_ == Request::FIRMWARE;
    const uint8_t expected_length = *this->request_ == Request::CLOCK ? 0 : 4;
    if (version ? byte < 2 : byte != expected_length)
      this->fail_request_(now);
  } else if (this->received_ >= 3 && this->received_ == static_cast<size_t>(this->response_[1]) + 3) {
    if (checksum(this->response_.data(), this->received_ - 1) == byte)
      this->finish_request_(now);
    else
      this->fail_request_(now);
  }
}

void PetwalkUart::fail_request_(uint32_t now) {
  if (this->setting_change_ &&
      ((this->setting_change_->phase == SettingPhase::CHECK_POSITION && *this->request_ == Request::POSITION) ||
       (this->setting_change_->phase == SettingPhase::READ && this->matches_setting_read_(*this->request_)))) {
    this->finish_setting_("Could not read current state; nothing written");
  }
  switch (*this->request_) {
    case Request::CLOCK:
      this->finish_setting_("No valid clock acknowledgment; check the door display");
      break;
    case Request::POSITION:
      this->position_.value.reset();
      this->update_feature_mask_({}, now);
      if (this->move_ == Move::CHECK_POSITION) {
        this->move_ = Move::IDLE;
        this->movement_status_ = "Position check failed";
      }
      break;
    case Request::MODE:
      this->mode_.value.reset();
      break;
    case Request::FEATURES:
      this->update_feature_mask_({}, now);
      break;
    case Request::PARAMETER:
      this->parameters_[*this->argument_].value.reset();
      break;
    case Request::OPENING_CODE:
    case Request::RFID_SLOT:
      this->opening_trigger_ = "Unknown (event query failed)";
      break;
    case Request::TOGGLE:
      if (this->move_ == Move::VERIFY)
        this->movement_status_ = "Toggle reply missing or invalid; checking position";
      break;
    default:
      break;
  }
  this->request_.reset();
  this->errors_++;
  this->last_activity_ = now;
  // Late replies to indexed queries cannot be matched to a parameter ID.
  this->quiet_ms_ = 200;
}

std::string PetwalkUart::decode_version_() const {
  const size_t length = this->response_[1] - 1;
  const auto *text = this->response_.data() + 2;
  if (text[length] != 0)
    return {};
  for (size_t index = 0; index < length; index++) {
    if (text[index] < 0x20 || text[index] > 0x7E)
      return {};
  }
  return std::string(reinterpret_cast<const char *>(text), length);
}

void PetwalkUart::finish_request_(uint32_t now) {
  const Request request = *this->request_;
  if (request == Request::CLOCK) {
    this->finish_setting_("Clock acknowledged; check the door display");
  } else if (request == Request::BOOTLOADER || request == Request::FIRMWARE) {
    auto &version = request == Request::BOOTLOADER ? this->bootloader_version_ : this->firmware_version_;
    version = this->decode_version_();
    if (version.empty()) {
      this->fail_request_(now);
      return;
    }
  } else {
    const uint32_t value = (uint32_t(this->response_[2]) << 24) | (uint32_t(this->response_[3]) << 16) |
                           (uint32_t(this->response_[4]) << 8) | uint32_t(this->response_[5]);
    switch (request) {
      case Request::POSITION:
        this->update_position_(value, now);
        break;
      case Request::MODE:
        this->mode_ = {value, now};
        break;
      case Request::FEATURES:
        if (this->position_.fresh(now, POSITION_MAX_AGE_MS))
          this->update_feature_mask_(value, now);
        break;
      case Request::PARAMETER:
        this->parameters_[*this->argument_] = {value, now};
        break;
      case Request::TOGGLE:
        if (this->move_ == Move::VERIFY) {
          this->toggle_acknowledged_ = value == 0;
          this->movement_status_ = value == 0 ? "Awaiting endpoint" : "Unexpected toggle reply; checking position";
        }
        break;
      case Request::OPENING_CODE:
        this->opening_code_ = value;
        if (value == 0) {
          this->opening_trigger_ = "Remote";
        } else if (value == 1000) {
          this->opening_trigger_ = "Motion";
        } else {
          this->event_query_ = Request::RFID_SLOT;
        }
        break;
      case Request::RFID_SLOT:
        this->rfid_slot_ = value;
        if (*this->opening_code_ == uint64_t(value) + 1)
          this->opening_trigger_ = "RFID entry";
        else if (*this->opening_code_ == uint64_t(value) + 101)
          this->opening_trigger_ = "RFID exit";
        else
          this->opening_trigger_ = "Unknown (RFID slot mismatch)";
        break;
      default:
        break;
    }
    if (this->setting_change_)
      this->process_setting_reply_(request, value, now);
  }
  this->request_.reset();
  this->quiet_ms_ = 10;
}

bool PetwalkUart::matches_setting_read_(Request request) const {
  return request == this->setting_change_->read &&
         (request != Request::PARAMETER || this->argument_ == this->setting_change_->selector);
}

PetwalkUart::Request PetwalkUart::setting_write_command_() const {
  switch (this->setting_change_->read) {
    case Request::MODE:
      return Request::TOGGLE;
    case Request::FEATURES:
      return this->setting_change_->target ? Request::SET_FEATURE : Request::CLEAR_FEATURE;
    default:
      return Request::WRITE_PARAMETER;
  }
}

void PetwalkUart::process_setting_reply_(Request request, uint32_t value, uint32_t now) {
  auto &setting = *this->setting_change_;
  if (setting.phase == SettingPhase::CHECK_POSITION && request == Request::POSITION) {
    if (value <= 1)
      setting.phase = SettingPhase::READ;
    else
      this->finish_setting_("Mode change refused while position is intermediate or unknown");
    return;
  }
  if (setting.phase == SettingPhase::VERIFY && request == this->setting_write_command_()) {
    setting.acknowledged = value == 0;
    return;
  }
  if (!this->matches_setting_read_(request))
    return;

  const uint32_t actual = request == Request::FEATURES ? value & setting.selector : value;
  if (setting.phase == SettingPhase::READ) {
    if (actual == setting.target) {
      this->finish_setting_("Already set");
    } else if (request == Request::MODE && actual != 0 && actual != UINT32_MAX) {
      this->finish_setting_("Unknown operating mode; nothing written");
    } else {
      setting.phase = SettingPhase::WRITE;
      setting.checked_at = now;
    }
  } else if (setting.phase == SettingPhase::VERIFY && actual == setting.target) {
    this->finish_setting_(setting.acknowledged ? "Setting confirmed"
                                               : "Setting observed without a valid acknowledgment");
  }
}

void PetwalkUart::finish_setting_(const char *status) {
  this->setting_change_.reset();
  this->setting_status_ = status;
}

bool PetwalkUart::poll_setting_(uint32_t now) {
  auto &setting = *this->setting_change_;
  if (setting.read == Request::CLOCK) {
    if (!this->online()) {
      this->finish_setting_("Door UART unavailable");
      return false;
    }
    const uint32_t elapsed_seconds = (now - setting.started_at) / 1000u;
    this->start_request_(Request::CLOCK, now, (setting.target + elapsed_seconds) % 86400u);
    this->setting_status_ = "Waiting for clock acknowledgment";
    return true;
  }
  if (setting.phase == SettingPhase::CHECK_POSITION) {
    this->start_request_(Request::POSITION, now);
    return true;
  }
  if (setting.phase == SettingPhase::WRITE) {
    if (!this->online() || now - setting.checked_at > MOVEMENT_CHECK_MAX_AGE_MS ||
        (setting.read == Request::MODE && !this->position_.fresh(now, MODE_POSITION_MAX_AGE_MS))) {
      this->finish_setting_("Preflight expired; nothing written");
      return false;
    }
    const Request command = this->setting_write_command_();
    setting.phase = SettingPhase::VERIFY;
    setting.started_at = now;
    setting.last_verify_at = now;
    this->setting_status_ = "Waiting for setting readback";
    if (command == Request::WRITE_PARAMETER)
      this->start_request_(command, now, setting.selector, setting.target);
    else
      this->start_request_(command, now, command == Request::TOGGLE ? 0x01 : setting.selector);
    return true;
  }
  if (setting.phase == SettingPhase::VERIFY && now - setting.last_verify_at < SETTING_VERIFY_POLL_MS)
    return false;

  setting.last_verify_at = now;
  this->start_request_(setting.read, now,
                       setting.read == Request::PARAMETER ? std::optional<uint32_t>(setting.selector) : std::nullopt);
  return true;
}

void PetwalkUart::update_feature_mask_(std::optional<uint32_t> feature_mask, uint32_t now) {
  const bool changed = this->features_.value != feature_mask;
  this->features_ = {feature_mask, now};
  if (changed)
    this->feature_mask_callbacks_.call(feature_mask);
}

void PetwalkUart::update_position_(uint32_t value, uint32_t now) {
  if (this->position_.fresh(now, POSITION_MAX_AGE_MS) && *this->position_.value == 1 &&
      (value == 0 || value == 2)) {
    this->opening_trigger_ = "Reading opening event";
    this->opening_code_.reset();
    this->rfid_slot_.reset();
    this->event_query_ = Request::OPENING_CODE;
  }
  this->position_ = {value, now};

  if (this->move_ == Move::CHECK_POSITION) {
    if (value == this->target_position_) {
      this->move_ = Move::IDLE;
      this->movement_status_ = "Already at requested endpoint";
    } else if (value <= 1) {
      if (!this->target_position_)
        this->target_position_ = 1u - value;
      this->move_ = Move::SEND_TOGGLE;
    } else {
      this->move_ = Move::IDLE;
      this->movement_status_ = "Movement refused: door is intermediate or unknown";
    }
  } else if (this->move_ == Move::VERIFY && value == this->target_position_) {
    this->move_ = Move::IDLE;
    this->movement_status_ = this->toggle_acknowledged_ ? "Endpoint confirmed"
                                                        : "Endpoint observed without a valid toggle acknowledgment";
  }
}

void PetwalkUart::poll_(uint32_t now) {
  if (this->move_ == Move::QUEUE_CHECK) {
    this->move_ = Move::CHECK_POSITION;
    this->start_request_(Request::POSITION, now);
    return;
  }
  if (this->move_ == Move::SEND_TOGGLE) {
    if (!this->position_.fresh(now, MOVEMENT_CHECK_MAX_AGE_MS)) {
      this->move_ = Move::IDLE;
      this->movement_status_ = "Movement refused: position check expired";
      return;
    }
    this->move_ = Move::VERIFY;
    this->toggle_sent_at_ = now;
    this->toggle_acknowledged_ = false;
    this->start_request_(Request::TOGGLE, now, 0x36);
    return;
  }
  if (this->setting_change_ && this->poll_setting_(now))
    return;
  if (this->event_query_) {
    this->start_request_(*this->event_query_, now);
    this->event_query_.reset();
    return;
  }

  const uint32_t position_interval = this->move_ == Move::VERIFY ? MOVEMENT_VERIFY_POLL_MS : POSITION_POLL_MS;
  if (now - this->last_position_poll_ >= position_interval) {
    this->start_request_(Request::POSITION, now);
    return;
  }
  // Start with a known status query even if the installed firmware lacks version replies.
  if (!this->online())
    return;
  if (!this->bootloader_requested_) {
    this->bootloader_requested_ = true;
    this->start_request_(Request::BOOTLOADER, now);
    return;
  }
  if (!this->firmware_requested_) {
    this->firmware_requested_ = true;
    this->start_request_(Request::FIRMWARE, now);
    return;
  }
  if (now - this->last_details_poll_ < DETAILS_POLL_MS)
    return;

  this->last_details_poll_ = now;
  if (this->detail_index_ == 0)
    this->start_request_(Request::MODE, now);
  else if (this->detail_index_ == 1)
    this->start_request_(Request::FEATURES, now);
  else
    this->start_request_(Request::PARAMETER, now, this->detail_index_ - 2);
  this->detail_index_ = (this->detail_index_ + 1) % (2 + this->parameters_.size());
}

}  // namespace esphome::petwalk_uart
