#pragma once

#include "esphome.h"
#include <nvs_flash.h>
#include <nvs.h>
#include <vector>
#include <map>
#include <deque>
#include <cmath>
#include <functional>

// Rollus Timing Konstanten (aus SIGNALduino Analyse)
// Bit-Dauer: 800 us (1250 Baud), Halb-Bit: 400 us
#define ROLLUS_HALF_BIT_US    400
#define ROLLUS_SYNC_GAP_US    4600
#define ROLLUS_PREAMBLE_PAIRS 50
#define ROLLUS_REPEAT_COUNT   5

// Klartext-Kommandos (P[2])
#define ROLLUS_CMD_UP   0x80
#define ROLLUS_CMD_STOP 0x40
#define ROLLUS_CMD_DOWN 0x20
#define ROLLUS_CMD_PROG 0xA0

struct RollusShutter {
  uint8_t id;
  uint16_t serial;
  uint8_t channel;
  uint8_t current_T;
  esphome::cover::Cover *cover;
};

struct RollusTxItem {
  uint8_t target_id;
  uint8_t cmdCode;
};

class RollusProtocol {
 private:
  std::map<uint8_t, RollusShutter> shutters;
  std::deque<RollusTxItem> tx_queue;
  uint32_t last_tx_time = 0;
  uint32_t tx_cooldown_ms = 450;
  bool suppress_tx = false;

  std::function<void(const std::vector<int32_t>&)> transmit_func = nullptr;

  void getNvsKey(uint16_t serial, uint8_t channel, char* out_key) {
    snprintf(out_key, 16, "s_%04X_%02X", serial, channel);
  }

  // Standard-CRC-8 (Polynom 0x07, MSB-first, Init 0x00, Final-XOR 0x0C) über 6 Klartext-Bytes P[1..6]
  uint8_t crc8_rollus(const uint8_t* p1_to_p6) const {
    uint8_t crc = 0x00;
    for (int i = 0; i < 6; i++) {
      crc ^= p1_to_p6[i];
      for (int bit = 0; bit < 8; bit++) {
        if (crc & 0x80) {
          crc = static_cast<uint8_t>((crc << 1) ^ 0x07);
        } else {
          crc = static_cast<uint8_t>(crc << 1);
        }
      }
    }
    return static_cast<uint8_t>(crc ^ 0x0C);
  }

  uint8_t normalizeCmd(uint8_t cmd) const {
    return static_cast<uint8_t>(cmd & 0xFE);
  }

  const char* cmdToString(uint8_t cmd) const {
    uint8_t c = normalizeCmd(cmd);
    if (c == ROLLUS_CMD_UP) return "HOCH";
    if (c == ROLLUS_CMD_DOWN) return "RUNTER";
    if (c == ROLLUS_CMD_PROG) return "PROG";
    return "STOP";
  }

  int findShutterByRf(uint16_t serial, uint8_t channel) const {
    for (const auto &kv : shutters) {
      if (kv.second.serial == serial && kv.second.channel == channel) {
        return kv.first;
      }
    }
    return -1;
  }

 public:
  void set_transmitter_fn(std::function<void(const std::vector<int32_t>&)> fn) {
    this->transmit_func = fn;
  }

  void set_tx_cooldown(uint32_t ms) {
    this->tx_cooldown_ms = ms;
  }

  void notify_tx() {
    this->last_tx_time = esphome::millis();
  }

  // Sofortiges Senden ohne Warteschlange
  void send_immediate(uint8_t target_id, uint8_t cmdCode) {
    if (!this->transmit_func) {
      ESP_LOGE("Rollus", "Transmitter nicht gesetzt! Bitte 'rollus.set_transmitter_fn(...);' in on_boot aufrufen.");
      return;
    }
    auto pulses = this->buildPulseVector(target_id, cmdCode);
    this->transmit_func(pulses);
    this->last_tx_time = esphome::millis();
  }

  // Reiht einen Rollus-Befehl in die Sende-Warteschlange (Queue) ein
  void send(uint8_t target_id, uint8_t cmdCode) {
    if (this->suppress_tx) {
      return; // Unterdrückt Senden, wenn der Befehl von der physischen Fernbedienung stammt
    }
    if (this->tx_queue.size() >= 16) {
      ESP_LOGW("Rollus", "TX-Queue voll (16 Einträge)! Befehl 0x%02X für ID 0x%02X verworfen.",
               cmdCode, target_id);
      return;
    }
    this->tx_queue.push_back({target_id, cmdCode});
    ESP_LOGD("Rollus", "TX-Queue: Befehl 0x%02X fuer ID 0x%02X eingereiht (Warteschlange: %u)",
             cmdCode, target_id, (unsigned)this->tx_queue.size());
  }

  void send(uint8_t cmdCode) {
    if (shutters.empty()) {
      ESP_LOGE("Rollus", "Kein Rolladen registriert! Bitte ID uebergeben: rollus.send(id, cmd);");
      return;
    }
    send(shutters.begin()->first, cmdCode);
  }

  // Abarbeiten der Sende-Warteschlange (wird über on_loop in rollus.yaml aufgerufen)
  void loop() {
    if (this->tx_queue.empty()) return;

    uint32_t now = esphome::millis();
    if (now - this->last_tx_time < this->tx_cooldown_ms) {
      return; // Mindestabstand zwischen Funkaussendungen einhalten
    }

    auto item = this->tx_queue.front();
    this->tx_queue.pop_front();

    send_immediate(item.target_id, item.cmdCode);
  }

  // Registrierung eines Rolladens mit eigener Nummer (id), 16-Bit-Seriennummer und Kanal-Byte
  void register_shutter(uint8_t id, uint16_t serial, uint8_t channel, esphome::cover::Cover *cover = nullptr) {
    RollusShutter s;
    s.id = id;
    s.serial = serial;
    s.channel = channel;
    s.cover = cover;
    s.current_T = 1;

    // Gespeicherten Zählerstand für diese Funk-Adresse (serial + channel) aus NVS laden
    char key[16];
    getNvsKey(serial, channel, key);
    nvs_handle_t handle;
    if (nvs_open("rollus", NVS_READWRITE, &handle) == ESP_OK) {
      uint8_t val = 1;
      if (nvs_get_u8(handle, key, &val) == ESP_OK) {
        s.current_T = val;
      } else {
        // Einmalige Migration von altem NVS-Key ("c_%02X") auf neuen Key ("s_%04X_%02X")
        uint8_t legacy_id = static_cast<uint8_t>(channel ^ ((serial >> 8) & 0xFF));
        char legacy_key[16];
        snprintf(legacy_key, sizeof(legacy_key), "c_%02X", legacy_id);
        if (nvs_get_u8(handle, legacy_key, &val) == ESP_OK) {
          s.current_T = val;
          nvs_set_u8(handle, key, val);
          nvs_commit(handle);
        }
      }
      nvs_close(handle);
    }

    shutters[id] = s;
    ESP_LOGI("Rollus", "Rolladen #%u registriert -> Seriennr: 0x%04X, Kanal: 0x%02X, Zaehler T: %u (0x%02X)",
             id, serial, channel, s.current_T, s.current_T);
  }

  uint8_t get_counter(uint8_t id) {
    if (shutters.find(id) != shutters.end()) {
      return shutters[id].current_T;
    }
    return 0;
  }

  uint8_t get_counter() {
    if (!shutters.empty()) {
      return shutters.begin()->second.current_T;
    }
    return 1;
  }

  void set_counter(uint8_t id, uint8_t new_t) {
    if (shutters.find(id) == shutters.end()) {
      ESP_LOGW("Rollus", "set_counter: Rolladen #%u nicht registriert!", id);
      return;
    }
    auto &s = shutters[id];
    s.current_T = new_t;

    char key[16];
    getNvsKey(s.serial, s.channel, key);
    nvs_handle_t handle;
    if (nvs_open("rollus", NVS_READWRITE, &handle) == ESP_OK) {
      nvs_set_u8(handle, key, new_t);
      nvs_commit(handle);
      nvs_close(handle);
    }
  }

  // T -> c (taster-spezifische Sprünge mit festen XOR-Offsets: STOP ^ 0xC0, RUNTER ^ 0xA0)
  uint8_t getCFromT(uint8_t T, uint8_t cmd) {
    uint8_t c = normalizeCmd(cmd);
    if (c == ROLLUS_CMD_STOP) return T ^ 0xC0;
    if (c == ROLLUS_CMD_DOWN) return T ^ 0xA0;
    return T;
  }

  // c -> T (Umkehrfunktion, bei XOR identisch)
  uint8_t getTFromC(uint8_t c, uint8_t cmd) {
    uint8_t cmd_norm = normalizeCmd(cmd);
    if (cmd_norm == ROLLUS_CMD_STOP) return c ^ 0xC0;
    if (cmd_norm == ROLLUS_CMD_DOWN) return c ^ 0xA0;
    return c;
  }

  void calculateFrame(uint8_t target_id, uint8_t T, uint8_t cmdCode, uint8_t* rawFrame) {
    if (shutters.find(target_id) == shutters.end()) {
      ESP_LOGE("Rollus", "Rolladen #%u nicht registriert!", target_id);
      return;
    }
    const auto &s = shutters[target_id];
    uint8_t cmd_norm = normalizeCmd(cmdCode);
    uint8_t c = getCFromT(T, cmd_norm);

    uint8_t p[6];
    p[0] = 0x01;                                         // P[1]: Protokoll-Header
    p[1] = cmd_norm;                                     // P[2]: Tasten-Bits (0x80/0x40/0x20/0xA0)
    p[2] = s.channel;                                    // P[3]: Kanal-/Typ-Byte
    p[3] = static_cast<uint8_t>((s.serial >> 8) & 0xFF); // P[4]: Seriennummer High-Byte
    p[4] = static_cast<uint8_t>(s.serial & 0xFF);        // P[5]: Seriennummer Low-Byte
    p[5] = static_cast<uint8_t>(p[4] ^ c);               // P[6]: Rolling-Code

    uint8_t crc = crc8_rollus(p);
    rawFrame[0] = crc;
    for (int i = 0; i < 5; i++) {
      rawFrame[i + 1] = static_cast<uint8_t>(p[i] ^ crc);
    }
    rawFrame[6] = p[5];
    rawFrame[7] = crc;
  }

  std::vector<int32_t> buildPulseVector(uint8_t cmdCode) {
    if (shutters.empty()) return {};
    return buildPulseVector(shutters.begin()->first, cmdCode);
  }

  // Erzeugt den Roh-Pulsvektor für remote_transmitter für eine registrierte Rolladen-ID
  std::vector<int32_t> buildPulseVector(uint8_t target_id, uint8_t cmdCode) {
    if (shutters.find(target_id) == shutters.end()) {
      ESP_LOGE("Rollus", "Senden fehlgeschlagen: Rolladen #%u nicht registriert!", target_id);
      return {};
    }

    // Zaehler herunterzaehlen (echte Fernbedienung zaehlt 255 -> 0 rueckwaerts)
    uint8_t new_T = (shutters[target_id].current_T - 1) & 0xFF;
    set_counter(target_id, new_T);

    uint8_t rawFrame[8] = {0};
    calculateFrame(target_id, new_T, cmdCode, rawFrame);

    const char* cmd_str = cmdToString(cmdCode);
    const auto &s = shutters[target_id];
    ESP_LOGI("Rollus", "Sende %s (0x%02X) fuer Rolladen #%u (0x%04X/%02X) mit Zaehler T=%u (0x%02X)",
             cmd_str, normalizeCmd(cmdCode), target_id, s.serial, s.channel, new_T, new_T);
    ESP_LOGD("Rollus", "SendeFrame: %02X %02X %02X %02X %02X %02X %02X %02X",
             rawFrame[0], rawFrame[1], rawFrame[2], rawFrame[3],
             rawFrame[4], rawFrame[5], rawFrame[6], rawFrame[7]);

    std::vector<int32_t> pulses;

    for (int rep = 0; rep < ROLLUS_REPEAT_COUNT; rep++) {
      // 1. Präambel: 35 Paare HIGH / LOW je 400 us
      for (int i = 0; i < ROLLUS_PREAMBLE_PAIRS; i++) {
        pulses.push_back(ROLLUS_HALF_BIT_US);
        pulses.push_back(-ROLLUS_HALF_BIT_US);
      }

      // 2. Sync-Lücke: 4600 us LOW
      pulses.push_back(-ROLLUS_SYNC_GAP_US);

      // 3. Start-Marker: 400 us HIGH, 400 us LOW
      pulses.push_back(ROLLUS_HALF_BIT_US);
      pulses.push_back(-ROLLUS_HALF_BIT_US);

      // 4. 64 Manchester-Datenbits (MSB zuerst)
      for (int byteIdx = 0; byteIdx < 8; byteIdx++) {
        uint8_t b = rawFrame[byteIdx];
        for (int bitIdx = 7; bitIdx >= 0; bitIdx--) {
          uint8_t bit = (b >> bitIdx) & 1;
          if (bit == 0) {
            pulses.push_back(ROLLUS_HALF_BIT_US);
            pulses.push_back(-ROLLUS_HALF_BIT_US);
          } else {
            pulses.push_back(-ROLLUS_HALF_BIT_US);
            pulses.push_back(ROLLUS_HALF_BIT_US);
          }
        }
      }
    }
    return pulses;
  }

  std::vector<int32_t> rx_stream;

  // Verarbeitet eingehende Roh-Pulse von remote_receiver
  void handleRxPulses(const std::vector<int32_t>& pulses) {
    if (pulses.empty()) return;

    // Pulse an den fortlaufenden Stream anhaengen
    rx_stream.insert(rx_stream.end(), pulses.begin(), pulses.end());

    // Wenn der Stream zu gross wird (ueber 800 Pulse), alte Daten verwerfen
    if (rx_stream.size() > 800) {
      rx_stream.erase(rx_stream.begin(), rx_stream.begin() + 400);
    }

    // Finde alle Sync-Gaps im Puffer (-3000 bis -7000 us)
    for (size_t g = 0; g < rx_stream.size(); g++) {
      if (rx_stream[g] < -3000 && rx_stream[g] > -7000) {
        int gap_idx = g;
        size_t last_p_idx = gap_idx;
        std::vector<uint8_t> half_bits;
        for (size_t i = gap_idx + 1; i < rx_stream.size(); i++) {
          int32_t p = rx_stream[i];
          uint8_t level = (p > 0) ? 1 : 0;
          int32_t abs_p = std::abs(p);
          int count = 0;
          if (abs_p >= 150 && abs_p <= 590) {
            count = 1;
          } else if (abs_p > 590 && abs_p <= 1200) {
            count = 2;
          } else {
            // Puls passt nicht (z.B. naechster Sync-Gap oder Pause)
            break;
          }
          for (int c = 0; c < count; c++) {
            half_bits.push_back(level);
          }
          last_p_idx = i;
          if (half_bits.size() >= 130) {
            break; // Frame komplett!
          }
        }

        if (half_bits.size() < 129) {
          if (last_p_idx + 1 < rx_stream.size()) {
            rx_stream.erase(rx_stream.begin(), rx_stream.begin() + gap_idx + 1);
            g = -1;
          }
          continue; // Ansonsten warten, falls das Signal am Stream-Ende noch unvollstaendig ist
        }

        // Wenn genau 129 Halb-Bits empfangen wurden und der nächste Puls ein LOW/Gap ist:
        if (half_bits.size() == 129) {
          half_bits.push_back(0); // Letztes Halb-Bit ist LOW (Sync-Lücke / Ruhepegel)
        }

        if (half_bits[0] != 1 || half_bits[1] != 0) {
          continue;
        }

        uint8_t raw_bytes[8] = {0};
        bool manchester_error = false;
        for (int bitIdx = 0; bitIdx < 64; bitIdx++) {
          uint8_t s1 = half_bits[2 + bitIdx * 2];
          uint8_t s2 = half_bits[2 + bitIdx * 2 + 1];
          uint8_t bit_val = 0;
          if (s1 == 1 && s2 == 0) {
            bit_val = 0;
          } else if (s1 == 0 && s2 == 1) {
            bit_val = 1;
          } else {
            manchester_error = true;
            break;
          }
          int bIdx = bitIdx / 8;
          int bitPos = 7 - (bitIdx % 8);
          raw_bytes[bIdx] |= (bit_val << bitPos);
        }
        if (manchester_error) continue;

    // Klartext-Entmaskierung gegen raw_bytes[0] (= CRC-8) und Validierung
    if (raw_bytes[0] == raw_bytes[7]) {
      uint8_t p[6];
      for (int k = 0; k < 5; k++) {
        p[k] = static_cast<uint8_t>(raw_bytes[k + 1] ^ raw_bytes[0]);
      }
      p[5] = raw_bytes[6];

      if (crc8_rollus(p) == raw_bytes[0] && p[0] == 0x01) {
        uint8_t remote_cmd = p[1];
        uint8_t remote_channel = p[2];
        uint16_t remote_serial = (static_cast<uint16_t>(p[3]) << 8) | p[4];
        uint8_t c = static_cast<uint8_t>(p[5] ^ p[4]);

        if (remote_cmd == ROLLUS_CMD_UP || remote_cmd == ROLLUS_CMD_STOP ||
            remote_cmd == ROLLUS_CMD_DOWN || remote_cmd == ROLLUS_CMD_PROG) {
          const char* cmd_str = cmdToString(remote_cmd);
          uint8_t new_T = getTFromC(c, remote_cmd);
          int found_id = findShutterByRf(remote_serial, remote_channel);

          // Prüfen, ob die Fernbedienung bereits registriert und einem Cover zugewiesen ist
          if (found_id >= 0 && shutters[found_id].cover != nullptr) {
            auto &s = shutters[found_id];
            set_counter(s.id, new_T);

            auto *cov = s.cover;
            this->suppress_tx = true;
            if (remote_cmd == ROLLUS_CMD_UP) {
              cov->make_call().set_command("OPEN").perform();
            } else if (remote_cmd == ROLLUS_CMD_DOWN) {
              cov->make_call().set_command("CLOSE").perform();
            } else if (remote_cmd == ROLLUS_CMD_STOP) {
              cov->make_call().set_command("STOP").perform();
            } else {
              ESP_LOGI("Rollus", ">>> Rolladen #%u (0x%04X/%02X): Programmieren (0xA0) empfangen | T=%u",
                       s.id, remote_serial, remote_channel, new_T);
            }
            this->suppress_tx = false;
          } else {
            // Unbekannte Fernbedienung: Seriennummer & Kanal direkt ausgeben
            static uint32_t last_unknown_ms = 0;
            static uint16_t last_unknown_serial = 0;
            static uint8_t last_unknown_ch = 0;
            static uint8_t last_unknown_t = 0;
            uint32_t now = esphome::millis();
            if (remote_serial != last_unknown_serial || remote_channel != last_unknown_ch ||
                new_T != last_unknown_t || (now - last_unknown_ms > 1500)) {
              last_unknown_ms = now;
              last_unknown_serial = remote_serial;
              last_unknown_ch = remote_channel;
              last_unknown_t = new_T;

              ESP_LOGW("Rollus", "Unbekannte FB -> Seriennr: 0x%04X | Kanal: 0x%02X | Taste: %s | T: %u",
                       remote_serial, remote_channel, cmd_str, new_T);
              ESP_LOGW("Rollus", ">>> In rollus.yaml unter on_boot einfuegen (X = freie Rolladen-Nr.):");
              ESP_LOGW("Rollus", "    rollus.register_shutter(X, 0x%04X, 0x%02X, id(rolladen_X));",
                       remote_serial, remote_channel);
            }
          }
        } else {
          static uint32_t last_special_ms = 0;
          static uint8_t last_special_cmd = 0;
          uint32_t now = esphome::millis();
          if (remote_cmd != last_special_cmd || (now - last_special_ms > 1000)) {
            last_special_ms = now;
            last_special_cmd = remote_cmd;
            ESP_LOGW("Rollus", "Sonder-Signal / Taste 0x%02X -> Seriennr: 0x%04X | Kanal: 0x%02X | P: %02X %02X %02X %02X %02X %02X",
                     remote_cmd, remote_serial, remote_channel, p[0], p[1], p[2], p[3], p[4], p[5]);
          }
        }

        // Verwerfe verarbeitete Pulse bis hinter dieses Frame
        rx_stream.erase(rx_stream.begin(), rx_stream.begin() + std::min(last_p_idx + 1, rx_stream.size()));
        // g auf -1 setzen, damit nach dem Schleifeninkrement (g++) wieder bei Index 0 begonnen wird
        g = -1;
        continue;
      }
    }
      }
    }
  }
};

inline RollusProtocol rollus;
