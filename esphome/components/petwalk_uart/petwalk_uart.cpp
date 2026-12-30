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

const char *PetwalkUart::mode_text() const {
  if (!this->online() || !this->mode_.fresh(millis(), DETAILS_MAX_AGE_MS))
    return "Unavailable";
  switch (*this->mode_.value) {
    case UINT32_MAX:
      return "On";
    case 0:
      return "Off";
    default:
      return "Unknown";
  }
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

std::string PetwalkUart::schedule_time(size_t index) const {
  const auto value = this->parameter_value_(index);
  if (!value)
    return "Unavailable";
  const unsigned minutes = *value;
  if (minutes > 1439)
    return "Unknown";
  char text[6];
  std::snprintf(text, sizeof(text), "%02u:%02u", minutes / 60, minutes % 60);
  return text;
}

std::string PetwalkUart::opening_code() const {
  return this->opening_code_ ? std::to_string(*this->opening_code_) : "Unknown";
}

std::string PetwalkUart::rfid_slot() const {
  return this->rfid_slot_ ? std::to_string(*this->rfid_slot_) : "Unknown";
}

void PetwalkUart::request_position(bool open) {
  if (this->move_ != Move::IDLE)
    return;
  if (this->query_only_ || !this->online()) {
    this->movement_status_ = this->query_only_ ? "Motor control disabled" : "Position unavailable";
    return;
  }
  this->target_position_ = open ? 0 : 1;
  this->move_ = Move::CHECK_POSITION;
  this->movement_status_ = "Checking door position";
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

  if (!this->request_ && now - this->last_activity_ >= this->quiet_ms_)
    this->poll_(now);
}

void PetwalkUart::start_request_(Request request, uint32_t now, std::optional<uint32_t> argument) {
  this->request_ = request;
  this->argument_ = argument;
  this->received_ = 0;
  this->started_at_ = now;
  if (request == Request::POSITION)
    this->last_position_poll_ = now;

  uint8_t frame[7]{static_cast<uint8_t>(request), 0};
  if (argument) {
    frame[1] = 4;
    for (size_t index = 0; index < 4; index++)
      frame[2 + index] = static_cast<uint8_t>(*argument >> (24 - 8 * index));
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
    if (version ? byte < 2 : byte != 4)
      this->fail_request_(now);
  } else if (this->received_ >= 3 && this->received_ == static_cast<size_t>(this->response_[1]) + 3) {
    if (checksum(this->response_.data(), this->received_ - 1) == byte)
      this->finish_request_(now);
    else
      this->fail_request_(now);
  }
}

void PetwalkUart::fail_request_(uint32_t now) {
  switch (*this->request_) {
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
  if (request == Request::BOOTLOADER || request == Request::FIRMWARE) {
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
        this->toggle_acknowledged_ = value == 0;
        this->movement_status_ = value == 0 ? "Awaiting endpoint" : "Unexpected toggle reply; checking position";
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
  }
  this->request_.reset();
  this->quiet_ms_ = 10;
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
  if (this->move_ == Move::CHECK_POSITION) {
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
