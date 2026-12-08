#pragma once

#include <algorithm>
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/cover/cover.h"
#include "esphome/components/number/number.h"
#include "esphome/components/button/button.h"
#include "esphome/components/rollus/rollus_protocol.h"

namespace esphome {
namespace rollus_comp {

class RollusHub : public Component {
 public:
  void loop() override { rollus.loop(); }
  float get_setup_priority() const override { return setup_priority::DATA; }
};

class RollusCover : public cover::Cover, public Component {
 public:
  void set_shutter_config(uint8_t nr, uint16_t serial, uint8_t channel) {
    this->shutter_nr_ = nr;
    this->serial_ = serial;
    this->channel_ = channel;
  }

  void set_open_duration(uint32_t ms) { this->open_duration_ms_ = ms; }
  void set_close_duration(uint32_t ms) { this->close_duration_ms_ = ms; }

  float get_setup_priority() const override { return setup_priority::DATA; }

  cover::CoverTraits get_traits() override {
    cover::CoverTraits traits;
    traits.set_supports_position(true);
    traits.set_supports_stop(true);
    traits.set_is_assumed_state(false);
    return traits;
  }

  void setup() override {
    rollus.register_shutter(this->shutter_nr_, this->serial_, this->channel_, this);

    auto restore = this->restore_state_();
    if (restore.has_value()) {
      restore->apply(this);
    } else {
      this->position = 0.0f;
    }
    this->current_operation = cover::COVER_OPERATION_IDLE;
    this->publish_state();
  }

  void loop() override {
    if (this->current_operation == cover::COVER_OPERATION_IDLE) {
      return;
    }

    const uint32_t now = millis();
    const bool opening = (this->current_operation == cover::COVER_OPERATION_OPENING);
    const float dir = opening ? 1.0f : -1.0f;
    uint32_t duration = opening ? this->open_duration_ms_ : this->close_duration_ms_;
    if (duration == 0) {
      duration = 1;
    }

    const float delta = static_cast<float>(now - this->last_recompute_time_) / static_cast<float>(duration);
    this->last_recompute_time_ = now;
    this->position = clamp(this->position + dir * delta, 0.0f, 1.0f);

    if ((opening && this->position >= this->target_position_) ||
        (!opening && this->position <= this->target_position_)) {
      this->position = this->target_position_;
      // Endstops are built-in; only send STOP for intermediate target positions
      if (this->target_position_ > 0.0f && this->target_position_ < 1.0f) {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_STOP);
      }
      this->current_operation = cover::COVER_OPERATION_IDLE;
      this->publish_state();
      return;
    }

    if (now - this->last_publish_time_ >= 1000) {
      this->last_publish_time_ = now;
      this->publish_state(false);
    }
  }

 protected:
  void control(const cover::CoverCall &call) override {
    if (call.get_stop()) {
      rollus.send(this->shutter_nr_, ROLLUS_CMD_STOP);
      this->current_operation = cover::COVER_OPERATION_IDLE;
      this->publish_state();
      return;
    }

    if (call.get_position().has_value()) {
      const float pos = *call.get_position();
      if (pos >= 1.0f) {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_UP);
        if (this->position < 1.0f) {
          this->start_direction_(cover::COVER_OPERATION_OPENING, 1.0f);
        } else {
          this->current_operation = cover::COVER_OPERATION_IDLE;
          this->publish_state();
        }
      } else if (pos <= 0.0f) {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_DOWN);
        if (this->position > 0.0f) {
          this->start_direction_(cover::COVER_OPERATION_CLOSING, 0.0f);
        } else {
          this->current_operation = cover::COVER_OPERATION_IDLE;
          this->publish_state();
        }
      } else if (pos > this->position) {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_UP);
        this->start_direction_(cover::COVER_OPERATION_OPENING, pos);
      } else if (pos < this->position) {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_DOWN);
        this->start_direction_(cover::COVER_OPERATION_CLOSING, pos);
      } else {
        rollus.send(this->shutter_nr_, ROLLUS_CMD_STOP);
        this->current_operation = cover::COVER_OPERATION_IDLE;
        this->publish_state();
      }
    }
  }

  void start_direction_(cover::CoverOperation op, float target) {
    this->target_position_ = target;
    this->current_operation = op;
    const uint32_t now = millis();
    this->last_recompute_time_ = now;
    this->last_publish_time_ = now;
    this->publish_state(false);
  }

  uint8_t shutter_nr_{0};
  uint16_t serial_{0};
  uint8_t channel_{0};
  uint32_t open_duration_ms_{30000};
  uint32_t close_duration_ms_{30000};
  float target_position_{0.0f};
  uint32_t last_recompute_time_{0};
  uint32_t last_publish_time_{0};
};

class RollusDurationNumber : public number::Number, public Component {
 public:
  void set_cover(RollusCover *cov) { this->cover_ = cov; }
  void set_is_open(bool is_open) { this->is_open_ = is_open; }
  void set_initial_value(float val) { this->initial_value_ = val; }

  float get_setup_priority() const override { return setup_priority::DATA; }

  void setup() override {
    float value = this->initial_value_;
    this->pref_ = global_preferences->make_preference<float>(this->get_object_id_hash());
    if (!this->pref_.load(&value)) {
      value = this->initial_value_;
    }
    this->publish_state(value);
    this->apply_duration_(value);
  }

 protected:
  void control(float value) override {
    this->publish_state(value);
    this->pref_.save(&value);
    this->apply_duration_(value);
  }

  void apply_duration_(float seconds) {
    if (this->cover_ == nullptr) {
      return;
    }
    const uint32_t ms = static_cast<uint32_t>(std::max(1.0f, seconds) * 1000.0f);
    if (this->is_open_) {
      this->cover_->set_open_duration(ms);
    } else {
      this->cover_->set_close_duration(ms);
    }
  }

  RollusCover *cover_{nullptr};
  bool is_open_{true};
  float initial_value_{30.0f};
  ESPPreferenceObject pref_;
};

class RollusProgButton : public button::Button {
 public:
  void set_shutter_nr(uint8_t nr) { this->shutter_nr_ = nr; }

 protected:
  void press_action() override { rollus.send(this->shutter_nr_, ROLLUS_CMD_PROG); }

  uint8_t shutter_nr_{0};
};

}  // namespace rollus_comp
}  // namespace esphome
