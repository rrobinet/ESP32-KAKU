// =====================================================================
// =====================================================================
//                 KAKU MASTER
// =====================================================================
// =====================================================================
//                INCLUDES
// =====================================================================

// --- ESP-NOW & WiFi ---
#include <ESP32_NOW.h>          // ESP-NOW protocol
#include <WiFi.h>               // WiFi stack (required for ESP-NOW)
#include <esp_wifi.h>           // Low-level WiFi control (stop, power, channel)

// --- GPIO & Sleep ---
#include <driver/rtc_io.h>      // RTC GPIO control for deep sleep wake-up
#include "esp_sleep.h"          // Deep / light sleep entry and wake cause
#include "esp_pm.h"             // Dynamic power management (light sleep)

// --- Storage ---
#include <Preferences.h>        // NVS (non-volatile) key-value storage

// --- FreeRTOS ---
#include "freertos/FreeRTOS.h"  // FreeRTOS kernel
#include "freertos/timers.h"    // Software timers (LED one-shot)
#include "freertos/task.h"      // Task creation and control
#include "freertos/semphr.h"    // Semaphores (reserved for future use)

// --- Peripheral Drivers ---
#include "driver/gpio.h"        // Low-level GPIO driver
#include "driver/uart.h"        // UART control (disable unused ports in production)
#include "driver/adc.h"         // ADC raw sampling for battery voltage
#include "esp_adc_cal.h"        // ADC calibration (voltage-to-mV conversion)

// =====================================================================
//                  VERSION
// =====================================================================
const String version = "2.4";   // Increment on every feature change or bug fix
                                // Mismatch with NVS triggers a clean reset
// =====================================================================
//                  DEBUG
// =====================================================================
// Uncomment to enable serial debug output; comment out for production builds
#define DEBUG

#ifdef DEBUG
  #define DEBUG_PRINT(x)     Serial.print(x)
  #define DEBUG_PRINTLN(x)   Serial.println(x)
  #define DEBUG_PRINTF(...)  Serial.printf(__VA_ARGS__)
#else
  #define DEBUG_PRINT(x)
  #define DEBUG_PRINTLN(x)
  #define DEBUG_PRINTF(...)
#endif

// =====================================================================
//                  SYSTEM OPTIONS
// =====================================================================
// Uncomment to enable deep sleep between button presses (MANDATORY)
#define DEEP_SLEEP

// =====================================================================
//                  HARDWARE — GPIO PIN ASSIGNMENTS
// =====================================================================

// --- Button inputs (RTC-capable, active LOW, wake from deep sleep) ---
const uint8_t onButtons[4]    = {1, 2, 4, 5};      // Individual unit ON  (units 1-4 offset by selector)
const uint8_t offButtons[4]   = {6, 7, 8, 17};     // Individual unit OFF
const uint8_t groupButtons[2] = {18, 21};          // [0] = Group ON, [1] = Group OFF

// Flat list of every wake-capable pin (used for RTC pull-up config and sleep mask)
const uint8_t usedRTCPins[]   = {1, 2, 4, 5, 6, 7, 8, 17, 18, 21};

// Unified button array for deep sleep mask construction and wake processing
const uint8_t allButtons[] = {
    onButtons[0],    onButtons[1],    onButtons[2],    onButtons[3],
    offButtons[0],   offButtons[1],   offButtons[2],   offButtons[3],
    groupButtons[0], groupButtons[1]
};
const int buttonCount = sizeof(allButtons) / sizeof(allButtons[0]);

// --- Selector switch (determines active unit bank: 1-4, 5-8, 9-12, 13-16) ---
#define GPIO_NONE 39                                // Pin 39 = position 0 (units 1-4); physically unused
const uint8_t selectorPins[4] = {GPIO_NONE, 40, 41, 42};

// --- Unused pins (isolated to prevent current leakage) ---
#ifdef DEBUG
  // Keep USB pins 19 & 20 alive for serial output
  const uint8_t unusedRTCPins[]    = {0, 3, 9, 11, 12, 13, 14, 15, 16};
  const uint8_t unusedNonRTCPins[] = {33, 34, 35, 36, 37, 38, 39, 47};
#else
  const uint8_t unusedRTCPins[]    = {0, 3, 9, 11, 12, 13, 14, 15, 16, 19, 20};
  const uint8_t unusedNonRTCPins[] = {33, 34, 35, 36, 37, 38, 39, 47, 48};
#endif

// --- LED outputs ---
const uint8_t ledPin = 45;                          // External LED — button acknowledgement feedback
#ifdef DEBUG
  const uint8_t INBUILD_LED_PIN = 48;               // Built-in LED — debug-only activity indicator
#endif

// =====================================================================
// BATTERY MEASUREMENT
// =====================================================================
#define BAT_EN_PIN      46              // Drives bottom of voltage divider
                                        // OUTPUT LOW = measure (current flows through divider)
                                        // INPUT      = idle   (high-Z, 0 µA draw)
#define BAT_ADC_PIN     10              // Analogue input pin (divider midpoint)
#define BAT_ADC_CHANNEL ADC1_CHANNEL_9  // ADC1 channel 9 mapped to GPIO10

// Voltage thresholds (mV) — based on divider 1/2 → Vbat = Vadc × 2
#define DIVIDER_SCALE   2.0f          // Voltage divider factor
#define BAT_LOW_MV      3600            // ~15 % charge remaining
#define BAT_MV_MIN      2500            // Sanity check lower bound
#define BAT_MV_MAX      4400            // Sanity check upper bound

// RTC-retained battery state — survives deep sleep; lost only on hard reset or power cut.
// isBatteryOK is plain RAM (reset to true on every boot) and is re-derived from these
// RTC flags by measureBattery(). Never use isBatteryOK before measureBattery() runs.
RTC_DATA_ATTR uint32_t bat_mv_filtered = UINT32_MAX;  // UINT32_MAX = uninitialised sentinel (first boot)
RTC_DATA_ATTR bool     bat_low         = false;        // true when filtered voltage <= BAT_LOW_MV

static esp_adc_cal_characteristics_t adc_chars;       // ADC calibration coefficients (recomputed each boot)
bool isBatteryOK = true;                               // RAM mirror of !(bat_low)
                                                       // Re-derived by measureBattery() on every boot
// =====================================================================
// LED STATE
// =====================================================================
// Active levels defined as named booleans so polarity is self-documenting
bool ledPinON    = LOW;                 // External LED is common-anode (LOW = ON)
bool ledPinOFF   = HIGH;
bool ledPinState = HIGH;                // Initialised OFF

#ifdef DEBUG
  bool INBUILD_LED_PIN_ON    = HIGH;    // Built-in LED is active HIGH
  bool INBUILD_LED_PIN_OFF   = LOW;
  bool INBUILD_LED_PIN_STATE = LOW;     // Initialised OFF
#endif
// ============================================================================
//                ESP-NOW CONFIGURATION
// ============================================================================
#define ESPNOW_WIFI_CHANNEL 6           // Fixed channel — all peers must match
#define WIFI_DBM            20          // TX power in dBm (max 20; can be reduce for shorter range / lower current)

const uint8_t broadcastAddress[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; // All-nodes broadcast

uint8_t  mac[6];                        // Device WiFi MAC address
uint64_t masterHashBasis;               // Pre-seeded FNV-1a hash basis (derived from MAC at init)

// ============================================================================
//                NVS (NON-VOLATILE STORAGE)
// ============================================================================
Preferences prefs;
uint64_t sequenceNumber = 0;            // Monotonic message counter — persisted to NVS to survive sleep

// ============================================================================
//                TIMING & BEHAVIOUR CONSTANTS
// ============================================================================
#define INACTIVITY_TIMEOUT_MS  3000     // ms of silence before entering deep sleep
#define DEBOUNCE_MS            50       // Button debounce window (ms)
#define TASK_DELAY_MS          50       // buttonTask polling interval (ms)
#define LED_TIMER_MS           200      // LED on-time for button acknowledgement (ms)
#define HOLD_DELAY_MS          500      // Minimum hold time before repeat action fires (ms)
// =============================================================================
//                GLOBAL STATE — SLEEP & ACTIVITY
// =============================================================================
uint64_t     wakeupMask        = 0;         // EXT1 bitmask of all wake-capable GPIO pins
uint64_t     wakeTriggerMask   = 0;         // EXT1 status captured immediately on wake
int          gpioNum           = 0;         // GPIO that triggered the current wake
int          GPIO_reason       = 0;         // Raw EXT1 wake status register value
unsigned long lastActivityTime = 0;         // Timestamp of last button event (ms)
unsigned long setupTime        = 0;         // Timestamp of setup() completion (ms)
bool          countdownStarted = false;     // True once first button press is seen

// ============================================================================
//                  GLOBAL STATE — DIMMING
// ============================================================================
bool    dimActive[4]       = {false, false, false, false};  // True while ON button is held
byte    dimValue[4]        = {0, 0, 0, 0};                  // Current dim level per button (0–100 %)
uint8_t dimStep[4]         = {0, 0, 0, 0};                  // Step counter (increments each second held)
unsigned long pressStartTime[4] = {0, 0, 0, 0};             // Hold start timestamp per ON button

// ============================================================================
//                  GLOBAL STATE — BUTTON REPEAT TIMERS
// ============================================================================
uint32_t lastOffPressTime[4]   = {0};   // Last broadcast time for each OFF button
uint32_t lastGroupPressTime[2] = {0};   // Last broadcast time for each GROUP button

// ============================================================================
//                FREERTOS HANDLES
// ============================================================================
static TimerHandle_t led_timer       = NULL;   // One-shot timer for LED auto-off
static TaskHandle_t  buttonTaskHandle = NULL;  // Handle for buttonTask (core 0)

// ============================================================================
//              ESP-NOW MESSAGE STRUCTURES
// ============================================================================

// Control command — master → slave
typedef struct __attribute__((packed)) {
    char     masterID[13];      // Sender MAC as 12-char uppercase hex + null
    uint64_t scrambled_seq;     // FNV-1a scrambled sequence number (anti-replay)
    byte     button;            // Target unit 1–16, or 0 for group command
    bool     buttonState;       // true = ON, false = OFF
    bool     group;             // true = command applies to all units
    byte     dimValue;          // Brightness 0–100 % (meaningful only when ON)
} struct_message;

struct_message masterData;      // Single reusable instance (populated before each send)

// Status broadcast — master → all (battery low, possible other Master events, etc.)
typedef struct __attribute__((packed)) {
    uint8_t msgId;              // Message type identifier (see MSG* defines below)
    char    slaveID[13];        // Sender MAC (mirrors masterID for a master node)
    char    masterID[13];       // Master MAC
    uint8_t unitNumber;         // 0 for master-originated messages
    bool    slaveState;         // ON/OFF — typically ON for master status broadcasts
} espnow_update_message;

espnow_update_message updateMsg;

// =============================================================================
//                  ESP-NOW MESSAGE TYPE IDENTIFIERS
// =============================================================================
#define MSGTMP  0xF9    // WebMaster Only: Temperature update message
#define MSGSTA  0xFA    // Operational:    command status reply
#define MSGREG  0xFB    // Configuration:  master registered
#define MSGDREG 0xFC    // Operational:    master deregistered
#define MSGNOK  0xFD    // Configuration:  no free registration slot
#define MSGBAT  0xFE    // Operational:    master battery LOW warning
// ============================================================================
//                  FUNCTION DECLARATIONS - Hardware & Identity
// ============================================================================
void     setGPIOs();                                        // Configure all GPIO pins (outputs, inputs, unused isolation)
void     setRTCInternal();                                  // Apply internal pull-ups to all RTC wake pins
uint8_t  getSelectorIndex();                                // Read selector switch → unit bank offset (0–3)
void     initMacIDs();                                      // Derive and save masterID + FNV hash basis from MAC (first run / version change)
void     getMacIDs();                                       // Restore masterID + hash basis from NVS into RAM
// ============================================================================
//                  FUNCTION DECLARATIONS -  NVS / Version
// ============================================================================
void     checkVersion();                                    // Compare stored firmware version; reset NVS and restart on mismatch
// ============================================================================
//                FUNCTION DECLARATIONS - WiFi & ESP-NOW
// ============================================================================
void     setupWiFi();                                       // Init WiFi in STA mode on fixed channel with reduced TX power
void     setupESPNOW();                                     // Init ESP-NOW stack and register broadcast peer
// ============================================================================
//                FUNCTION DECLARATIONS - Messaging
// ============================================================================
uint64_t fnv1a64_scramble(uint64_t seq);                    // FNV-1a continuation hash — scrambles sequence number for anti-replay
void     broadcastSlave(byte button, bool state,            // Build and send a control command to slave units
                        bool group, byte dim = 0);
void     broadcastUpdateStatus(uint8_t msgId);              // Send a status broadcast (e.g. battery low, or possible Master event)
// ============================================================================
//                FUNCTION DECLARATIONS - Battery
// ============================================================================
void     measureBattery();                                  // Sample ADC, apply EMA (Exponential Moving Average filter), update bat_low flags
// ============================================================================
//                FUNCTION DECLARATIONS - LED
// ============================================================================
void     activate_led();                                    // Turn LED on and (re)start the auto-off one-shot timer
static void led_off_callback(TimerHandle_t xTimer);         // FreeRTOS timer callback — turns LED off after LED_TIMER_MS
// ============================================================================
//                FUNCTION DECLARATIONS - Power and CPU
// ============================================================================
void     optimizeCPUFrequency();                            // Drop CPU from 240 MHz to 80 MHz (~60 % power saving)
void     disableUnusedPeripherals();                        // Stop Bluetooth and unused UARTs to reduce idle current

// --- Tasks ---
void     buttonTask(void *pvParameters);                    // FreeRTOS task — polls buttons, handles dimming, triggers sleep
// ============================================================================
// FUNCTION DECLARATIONS - Deep Sleep (DEEP_SLEEP builds only)
// ============================================================================
#ifdef DEEP_SLEEP
void     setDeepSleepMask();                                // Build EXT1 wake bitmask from all button pins
void     enterDeepSleep();                                  // Flush, deinit WiFi/BT, and call esp_deep_sleep_start()
void     processWakeTriggers();                             // Parse wakeTriggerMask and fire immediate commands on wake
#endif
// ============================================================================
//                FUNCTION DECLARATIONS - Debug helpers
// ============================================================================
#ifdef DEEP_SLEEP
  #ifdef DEBUG
void     print_wakeup_reason();                             // Print human-readable wake cause to serial
void     print_GPIO_wake_up();                              // Print GPIO number that triggered EXT1 wake
  #endif
#endif
// ============================================================================
//                     FUNCTION IMPLEMENTATIONS
// =============================================================================

//==============================================================================
// getSelectorIndex
//==============================================================================
// Purpose:
//   Read the 4-position slide selector switch and return the active bank
//   index (0–3), each corresponding to a group of 4 lighting units.
//
// Behavior:
//   1. Default to bank index 0 (no pin active)
//   2. Scan selectorPins[1..3] for a LOW signal
//   3. If a LOW pin is found, set value to that index and stop
//   4. Return the resolved bank index
//
// Use Case:
//   - Determines which group of 4 lighting units this controller addresses
//   - Called before any unit-specific read or write operation
//
// Notes:
//   - selectorPins[0] is GPIO_NONE (pin 39, always HIGH); loop skips it
//   - Switch is mechanically mutually exclusive — only one pin LOW at a time
//   - Bank mapping:
//       0 → units  1– 4
//       1 → units  5– 8
//       2 → units  9–12
//       3 → units 13–16
//==============================================================================
uint8_t getSelectorIndex() {
  uint8_t value = 0;  // Default to bank 0 (no active pin)
  for (int i = 1; i < 4; i++) {  // Skip index 0 (GPIO_NONE, never LOW)
    if (gpio_get_level((gpio_num_t)selectorPins[i]) == LOW) {
      value = i;
      break;  // Switch is mutually exclusive; first LOW wins
    }
  }
  return value;
}
//==============================================================================
// fnv1a64_scramble
//==============================================================================
// Purpose:
//   Produce a device-specific, sequence-dependent 64-bit hash value used
//   as the scrambled_seq field in every ESP-NOW command packet, allowing
//   slave units to verify packet authenticity.
//
// Behavior:
//   1. Resume the FNV-1a hash chain from masterHashBasis (MAC-seeded in
//      initMacIDs())
//   2. Iterate over all 8 bytes of seq (LSB first):
//      a. XOR the current byte into the hash
//      b. Multiply by FNV_PRIME to avalanche bits across the full 64 bits
//   3. Return the resulting hash value
//
// Use Case:
//   - Appended to every outgoing ESP-NOW command packet as scrambled_seq
//   - Slaves reproduce the same computation to authenticate the packet
//   - Deters spoofed or replayed commands on the lighting network
//
// Properties:
//   - Deterministic:   same seq + same device always produces the same output
//   - Avalanche:       a 1-bit seq change scrambles ~50% of output bits
//   - Device-specific: MAC-seeded basis ensures output differs across devices
//   - Lightweight:     only 8 iterations; MAC hashing overhead paid once at init
//
// Notes:
//   - FNV-1a is NOT a cryptographic primitive; provides lightweight anti-replay
//     protection suitable for a closed lighting network only
//   - masterHashBasis must be initialised by initMacIDs() before
//==============================================================================
uint64_t fnv1a64_scramble(uint64_t seq) {
    const uint64_t FNV_PRIME = 0x100000001b3;

    // Resume hash chain exactly where initMacIDs() left off
    uint64_t hash = masterHashBasis;

    // Process each byte of the sequence number (LSB first)
    for (int i = 0; i < 8; i++) {
        hash ^= (seq >> (8 * i)) & 0xFF;  // XOR next byte into hash
        hash *= FNV_PRIME;                // Multiply to spread bits
    }
    DEBUG_PRINT("[SCRAMBLE] Hash value: ");
    DEBUG_PRINTLN(hash);
    return hash;
}

//==============================================================================
// broadcastSlave
//==============================================================================
// Purpose:
//   Build and transmit a lighting control command to all slave units via
//   ESP-NOW broadcast, with sequence scrambling, NVS persistence, and an
//   optional battery-low follow-up.
//
// Behavior:
//   1. Populate masterData packet fields:
//        scrambled_seq  — FNV-1a hash of the current sequence number
//        button         — target unit (1–16) or 0 for a group command
//        buttonState    — true = ON / false = OFF
//        group          — true = command applies to all units simultaneously
//        dimValue       — brightness level 0–100% (relevant for ON only)
//   2. Transmit via esp_now_send() to the broadcast address
//   3. On ESP_OK (packet accepted by send queue):
//        - Increment sequenceNumber
//        - Persist new value to NVS so reboots never reuse a seen sequence
//   4. On failure: log the esp_err_t reason string
//   5. If isBatteryOK is false:
//        - Broadcast a MSGBAT status update via broadcastUpdateStatus()
//        - Flash the LED 4 times at 500 ms intervals as a local warning
//
// Use Case:
//   - Primary command path from master to all slave lighting units
//   - Called for every button press, group command, or dim adjustment
//
// Notes:
//   - ESP_OK confirms the packet was queued for transmission, not that any
//     slave received it; delivery is unacknowledged at this layer
//   - sequenceNumber is incremented only on ESP_OK to prevent gaps caused
//     by send-queue rejections
//   - NVS write occurs on every successful send; callers in high-frequency
//     loops should be aware of flash wear implications
//
// Parameters:
//   button  — target unit number (1–16), or 0 for a group command
//   state   — ON (true) / OFF (false)
//   group   — true to apply command to all units simultaneously
//   dim     — brightness level 0–100% (default 0; ignored for OFF commands)
//==============================================================================
void broadcastSlave(byte button, bool state, bool group, byte dim) {
    // Populate packet fields before transmission
    masterData.scrambled_seq = fnv1a64_scramble(sequenceNumber);
    masterData.button        = button;
    masterData.buttonState   = state;
    masterData.group         = group;
    masterData.dimValue      = dim;

    DEBUG_PRINTLN(F("[BROADCAST SLAVE] Sending Master Broadcast message..."));
    esp_err_t result = esp_now_send(broadcastAddress, (uint8_t *)&masterData, sizeof(masterData));

    if (result == ESP_OK) {
        // Packet accepted by send queue — safe to advance and persist sequence number
        sequenceNumber++;
        prefs.putULong64("seq", sequenceNumber);  // Persist so reboot never reuses this value
        DEBUG_PRINTLN(F("[BROADCAST SLAVE] Master Broadcast message queued successfully"));
        DEBUG_PRINT(F(" - Master ID: "));                   DEBUG_PRINTLN(masterData.masterID);
        DEBUG_PRINT(F(" - Unscrambled Sequence Number: "));  DEBUG_PRINTLN(sequenceNumber);
        DEBUG_PRINT(F(" - Scrambled Sequence: "));           DEBUG_PRINTLN(masterData.scrambled_seq);
        DEBUG_PRINT(F(" - Master Button: "));                DEBUG_PRINTLN(masterData.button);
        DEBUG_PRINTF(" - Master Button State: %s\n", masterData.buttonState ? "ON" : "OFF");
        DEBUG_PRINTF(" - Master Group: %s\n",         masterData.group       ? "ON" : "OFF");
        DEBUG_PRINTF(" - Master DIM value: %d\n",     masterData.dimValue);
    } else {
        DEBUG_PRINT(F("[BROADCAST SLAVE] Send failed: "));
        DEBUG_PRINTLN(esp_err_to_name(result));
    }

    // If battery is low, broadcast warning status and flash LED 4 times
    if (!isBatteryOK) {
        broadcastUpdateStatus(MSGBAT);
        for (int i = 0; i < 4; i++) {
            activate_led();
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
}
//==============================================================================
// broadcastUpdateStatus
//==============================================================================
// Purpose:
//   Transmit a status update packet to all peers via ESP-NOW broadcast,
//   used to propagate master-originated events (e.g. battery-low warning)
//   to WEB Masters and any other listening nodes.
//
// Behavior:
//   1. In DEBUG builds, log a human-readable warning for MSGBAT messages
//   2. Populate updateMsg packet fields:
//        msgId       — event identifier (e.g. MSGBAT)
//        unitNumber  — always 0; message originates from the master
//        slaveState  — always true; no other meaning for master-originated messages
//        masterID    — own MAC address copied from masterData
//        slaveID     — mirrors masterID for master-originated messages
//   3. Transmit via esp_now_send() to the broadcast address
//   4. Log full packet contents for diagnostics
//
// Use Case:
//   - Called by broadcastSlave() when isBatteryOK is false (MSGBAT)
//   - May be extended for other master-originated status events
//
// Notes:
//   - Return value of esp_now_send() is intentionally ignored here;
//     status broadcasts are fire-and-forget with no retry logic
//   - unitNumber and slaveState carry no operational meaning for
//     master-originated messages; set to fixed sentinel values (0 / true)
//
// Parameters:
//   msgId  — status message identifier (e.g. MSGBAT)
//==============================================================================
void broadcastUpdateStatus(uint8_t msgId) {
#ifdef DEBUG
    if (msgId == MSGBAT) {
        DEBUG_PRINTLN(F("[BROADCAST UPDATE] WARNING — Battery LOW"));
    }
#endif
    updateMsg.msgId      = msgId;
    updateMsg.unitNumber = 0;     // Always 0: message originates from the master
    updateMsg.slaveState = true;  // Sentinel value; no operational meaning here
    strcpy(updateMsg.masterID, masterData.masterID);  // Own MAC as master identifier
    strcpy(updateMsg.slaveID,  masterData.masterID);  // Mirrors masterID for master-originated messages

    esp_now_send(broadcastAddress, (uint8_t *)&updateMsg, sizeof(updateMsg));

    DEBUG_PRINTF("[BROADCAST UPDATE] ID 0x%02X | Slave %s | Master %s | Unit %d | State %s\n",
                 updateMsg.msgId,
                 updateMsg.slaveID, updateMsg.masterID,
                 updateMsg.unitNumber, updateMsg.slaveState ? "ON" : "OFF");
}
//==============================================================================
// setupWiFi
//==============================================================================
// Purpose:
//   Initialise the WiFi radio as a Station (STA) transport layer for
//   ESP-NOW, with no access-point association. Applies power settings
//   to balance idle current draw against transmission latency.
//
// Behavior:
//   1. Set WiFi mode to STA only (no AP or AP+STA)
//   2. Lock radio to ESPNOW_WIFI_CHANNEL (must match all peers)
//   3. Apply WIFI_PS_MIN_MODEM — modem sleeps between DTIM beacons,
//      saving ~1–3 mA at the cost of a small latency increase
//   4. Cap TX power to WIFI_DBM — reduce below 20 dBm if all devices
//      are within short range to lower transmit current
//
// Use Case:
//   - Called once at startup before ESP-NOW is initialised
//   - WiFi is used solely as a transport layer; no network association
//     or IP stack involvement is intended
//
// Notes:
//   - All ESP-NOW peers must be configured on the same channel as
//     ESPNOW_WIFI_CHANNEL or communication will fail silently
//   - WIFI_DBM is defined as a compile-time constant; lower the value
//     for short-range deployments to reduce current consumption
//==============================================================================
void setupWiFi() {
    DEBUG_PRINTLN(F("[SETUP WIFI] Initialising Wi-Fi in Station mode..."));
    WiFi.mode(WIFI_STA);                   // STA only — no AP or AP+STA
    WiFi.setChannel(ESPNOW_WIFI_CHANNEL);  // Lock to shared channel (all peers must match)
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);    // Modem sleep between beacons (~1–3 mA saving)
    esp_wifi_set_max_tx_power(WIFI_DBM);   // Cap TX power; lower for short-range deployments
    DEBUG_PRINTF("\n[SETUP WIFI] STA mode ready on channel %d\n", ESPNOW_WIFI_CHANNEL);
    DEBUG_PRINTF(" - TX power: %d dBm\n", WIFI_DBM);
}
//==============================================================================
// setupESPNOW
//==============================================================================
// Purpose:
//   Initialise the ESP-NOW protocol stack and register the broadcast peer
//   (FF:FF:FF:FF:FF:FF) so outgoing packets reach all slave nodes
//   simultaneously without requiring individual peer registration.
//
// Behavior:
//   1. Initialise ESP-NOW via esp_now_init(); abort on failure
//   2. Configure a broadcast peer entry:
//        peer_addr  — FF:FF:FF:FF:FF:FF (all nodes)
//        channel    — ESPNOW_WIFI_CHANNEL (must match setupWiFi())
//        encrypt    — false (no encryption on broadcast frames)
//   3. Register the peer via esp_now_add_peer(); log success or failure
//
// Use Case:
//   - Called once at startup, after setupWiFi()
//   - Enables broadcastSlave() and broadcastUpdateStatus() to transmit
//     without per-slave peer registration
//
// Notes:
//   - Must be called AFTER setupWiFi(); ESP-NOW depends on the WiFi radio
//     being initialised and locked to a channel
//   - Broadcast frames do not support ESP-NOW encryption by design;
//     replay protection is provided by the FNV-1a scrambled sequence number
//   - If esp_now_init() fails the function returns early; callers should
//     treat subsequent esp_now_send() failures as expected in that case
//==============================================================================
void setupESPNOW() {
    DEBUG_PRINTLN(F("[SETUP ESPNOW] Initialising ESP-NOW..."));

    if (esp_now_init() != ESP_OK) {
        DEBUG_PRINTLN(F("[SETUP ESPNOW] ❌ Init failed — aborting"));
        return;
    }

    // Register broadcast peer — no encryption for broadcast frames
    esp_now_peer_info_t peerInfo = {};
    peerInfo.channel = ESPNOW_WIFI_CHANNEL;
    peerInfo.encrypt = false;
    memcpy(peerInfo.peer_addr, broadcastAddress, 6);

    DEBUG_PRINTF(" - Broadcast address: %02X:%02X:%02X:%02X:%02X:%02X\n",
                 peerInfo.peer_addr[0], peerInfo.peer_addr[1], peerInfo.peer_addr[2],
                 peerInfo.peer_addr[3], peerInfo.peer_addr[4], peerInfo.peer_addr[5]);
    DEBUG_PRINTF(" - Master ID: %s\n", masterData.masterID);

    esp_err_t addResult = esp_now_add_peer(&peerInfo);
    if (addResult == ESP_OK) {
        DEBUG_PRINTLN(F("[SETUP ESPNOW] Broadcast peer registered successfully"));
    } else {
        DEBUG_PRINT(F("[SETUP ESPNOW] ⚠️  Failed to add peer: "));
        DEBUG_PRINTLN(esp_err_to_name(addResult));
    }
}
//==============================================================================
// checkVersion
//==============================================================================
// Purpose:
//   Guard against NVS data being misinterpreted after a firmware update by
//   comparing the stored version string against the compiled constant and
//   performing a clean NVS reset if they differ.
//
// Behavior:
//   1. Read stored version string from NVS (default "unknown" if absent)
//   2. If versions match: log confirmation and return — no action taken
//   3. If versions differ:
//        a. Write the new version string to NVS
//        b. Reset the sequence counter to 0 (old scrambled values are invalid
//           if initMacIDs() regenerates a new hash basis)
//        c. Delay 500 ms to allow pending serial output to flush (debug builds)
//        d. Call initMacIDs() to re-derive and persist masterID and
//           masterHashBasis for the new firmware
//        e. Restart the device so all runtime state is rebuilt cleanly
//
// Use Case:
//   - Called once at startup, before any NVS-dependent initialisation
//   - Prevents stale sequence numbers or hash values from a previous firmware
//     build causing authentication failures on slave units
//
// Notes:
//   - The 500 ms pre-restart delay is only meaningful in DEBUG builds where
//     serial output needs time to flush; harmless in release builds
//   - Sequence counter is reset to 0 because the hash basis produced by
//     initMacIDs() may differ between firmware versions, rendering any
//     previously seen scrambled values incompatible
//==============================================================================
void checkVersion() {
    DEBUG_PRINTLN(F("[CHECK VERSION] Reading stored version from NVS..."));
    String eVersion = prefs.getString("version", "unknown");

    if (version == eVersion) {
        DEBUG_PRINTLN(F(" ✔ Version match — no reset required"));
    } else {
        DEBUG_PRINTF(" ❌ Version mismatch (stored: %s, current: %s) — resetting NVS\n",
                     eVersion.c_str(), version.c_str());
        prefs.putString("version", version);  // Update stored version
        prefs.putULong64("seq", 0);           // Reset sequence counter (hash basis will change)
        vTaskDelay(pdMS_TO_TICKS(500));       // Let serial output flush before restart
        initMacIDs();                         // Regenerate and save masterID + hash basis
        ESP.restart();                        // Clean boot with updated NVS
    }
}
//==============================================================================
// initMacIDs
//==============================================================================
// Purpose:
//   Derive and persist two device-identity values from the WiFi MAC address.
//   Called once per firmware version by checkVersion() on a version mismatch.
//
// Behavior:
//   1. Read the 6-byte WiFi STA MAC address via esp_read_mac()
//   2. Format as a 12-character uppercase hex string → masterID
//      - Saved to NVS under key "masterID"
//      - Copied into masterData for inclusion in every outgoing packet
//   3. Seed an FNV-1a 64-bit hash from FNV_OFFSET_BASIS, then process
//      each of the 12 ASCII characters of masterID → masterHashBasis
//      - Saved to NVS under key "hashBasis"
//      - Allows fnv1a64_scramble() to continue the chain cheaply on every
//        transmission without reprocessing the MAC each time
//
// Use Case:
//   - Provides a stable, human-readable device identifier (masterID) for
//     packet filtering on slave units
//   - Pre-computes the MAC portion of the FNV-1a hash chain so per-message
//     scrambling only needs to process the 8 sequence bytes
//
// Notes:
//   - NVS keys written: "masterID" (string), "hashBasis" (uint64)
//   - masterHashBasis is stored globally and loaded at boot by loadPrefs()
//     so this function does not need to run on every startup
//==============================================================================
void initMacIDs() {
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    // Build 12-char uppercase hex string from 6-byte MAC
    char myMasterID[13];
    sprintf(myMasterID, "%02X%02X%02X%02X%02X%02X",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    prefs.putString("masterID", myMasterID);
    DEBUG_PRINTF("[INIT MAC IDs] Master ID: %s\n", myMasterID);

    // Pre-seed FNV-1a hash with full MAC string so per-message scrambling
    // only needs to process the 8 sequence bytes (saves CPU on every TX)
    const uint64_t FNV_PRIME = 0x100000001b3;
    masterHashBasis = 0xcbf29ce484222325ULL;  // FNV-1a 64-bit offset basis
    for (int i = 0; i < 12; i++) {
        masterHashBasis ^= (uint8_t)myMasterID[i];
        masterHashBasis *= FNV_PRIME;
    }
    prefs.putULong64("hashBasis", masterHashBasis);
    DEBUG_PRINTF("[INIT MAC IDs] Hash basis: %llu\n", masterHashBasis);
}

//==============================================================================
// getMacIDs
//==============================================================================
// Purpose:
//   Restore masterID and masterHashBasis from NVS into their runtime
//   variables on every boot or deep-sleep wake-up.
//
// Behavior:
//   1. Read "hashBasis" (uint64) from NVS → masterHashBasis
//   2. Read "masterID" (string) from NVS → masterData.masterID char array
//
// Use Case:
//   - Called at startup after loadPrefs() to make masterID and
//     masterHashBasis available to broadcastSlave() and fnv1a64_scramble()
//   - Fast counterpart to initMacIDs(): reloads the pre-calculated hash
//     basis rather than recomputing it from the MAC on every boot
//
// Notes:
//   - NVS keys read: "hashBasis" (uint64), "masterID" (string)
//   - Depends on initMacIDs() having written valid values during the first
//     boot of this firmware version; returns 0 / empty string if absent
//==============================================================================
void getMacIDs() {
    masterHashBasis = prefs.getULong64("hashBasis", 0);
    DEBUG_PRINTF("[GET MAC IDs] Hash basis: %llu\n", masterHashBasis);

    // Copy NVS string directly into the packed struct char array
    prefs.getString("masterID").toCharArray(masterData.masterID, sizeof(masterData.masterID));
    DEBUG_PRINTF("[GET MAC IDs] Master ID: %s\n", masterData.masterID);
}
//==============================================================================
// led_off_callback
//==============================================================================
// Purpose:
//   FreeRTOS one-shot timer callback that extinguishes the status LED
//   after LED_TIMER_MS milliseconds have elapsed.
//
// Behavior:
//   1. Set external LED pin LOW (always present)
//   2. In DEBUG builds, set built-in LED pin LOW as well
//
// Use Case:
//   - Fired automatically by the one-shot timer started in activate_led()
//   - Ensures the LED is never left on indefinitely without requiring
//     a blocking delay in the calling task
//
// Notes:
//   - Runs in the FreeRTOS timer daemon task context; must not block or
//     call non-ISR-safe APIs
//   - xTimer handle is provided by FreeRTOS but is not used here
//==============================================================================
static void led_off_callback(TimerHandle_t xTimer) {
    ledPinState = ledPinOFF;
    gpio_set_level((gpio_num_t)ledPin, ledPinState);
#ifdef DEBUG
    INBUILD_LED_PIN_STATE = INBUILD_LED_PIN_OFF;
    gpio_set_level((gpio_num_t)INBUILD_LED_PIN, INBUILD_LED_PIN_STATE);
#endif
}
//==============================================================================
// measureBattery
//==============================================================================
// Purpose:
//   Sample the battery voltage via a resistive divider, apply exponential
//   moving average filtering, and update the global battery status flags.
//
// Behavior:
//   1.  Recover isBatteryOK from RTC-retained flags (bat_low)
//       — plain RAM is lost across deep sleep; RTC memory persists
//   2.  Configure ADC1 at 12-bit / 11 dB attenuation with IDF calibration
//   3.  Enable voltage divider: set BAT_EN_PIN OUTPUT LOW to allow current
//       flow through the R1/R2 divider; delay 1 ms to settle
//   4.  Collect 16 raw ADC samples 2 ms apart and accumulate their sum
//   5.  Disable voltage divider: return BAT_EN_PIN to INPUT (high-Z)
//       to eliminate leakage current during sleep
//   6.  Average the 16 samples, convert to mV via IDF calibration, then
//       scale by DIVIDER_SCALE (2.0) to recover Vbat
//   7.  Discard out-of-range readings (< BAT_MV_MIN or > BAT_MV_MAX);
//       fall through so EMA and flags are still updated from last valid value
//   8.  Detect cold boot (ESP_RST_POWERON, ESP_RST_BROWNOUT, ESP_RST_UNKNOWN)
//       to avoid blending with a stale or uninitialised RTC filter value
//   9.  Apply EMA (α ≈ 0.1, weight 9:1): seed directly on cold boot or when
//       bat_mv_filtered == UINT32_MAX; blend on all subsequent wakes
//   10. Update bat_low and isBatteryOK from the filtered voltage
//
// Use Case:
//   - Called at startup and after each deep-sleep wake to maintain an
//     up-to-date battery status before any transmission or UI update
//
// Hardware:
//   - BAT_EN_PIN (GPIO46): drives the bottom leg of a 220 kΩ / 220 kΩ
//     divider; OUTPUT LOW enables sampling, INPUT (high-Z) cuts leakage
//   - BAT_ADC_CHANNEL (ADC1_CH9 / GPIO10): samples the divider midpoint
//
// Globals Updated:
//   bat_mv_filtered  — smoothed battery voltage in mV (RTC-retained)
//   bat_low          — true when voltage ≤ BAT_LOW_MV (~15% charge)
//   isBatteryOK      — false when bat_low is set
//
// Notes:
//   - 16-sample average reduces ADC noise (~±30 mV at 12-bit / 11 dB)
//   - Out-of-range readings are silently discarded; the last valid filtered
//     value is preserved to avoid spurious low-battery events
//   - The UINT32_MAX guard in step 10 is defensive; raw_mv from ADC
//     conversion cannot reach that value in practice
//==============================================================================
void measureBattery() {
    // ── Step 1: Recover isBatteryOK from RTC-retained flags 
    // After deep sleep the CPU fully resets and isBatteryOK (plain RAM).
    isBatteryOK = !(bat_low);

    // ── Step 2: Configure and calibrate ADC 
    esp_adc_cal_characterize(ADC_UNIT_1, ADC_ATTEN_DB_11,
                             ADC_WIDTH_BIT_12, 1100, &adc_chars);
    adc1_config_width(ADC_WIDTH_BIT_12);
    adc1_config_channel_atten(BAT_ADC_CHANNEL, ADC_ATTEN_DB_11);

    // ── Step 3: Enable voltage divider 
    // BAT_EN_PIN OUTPUT LOW → current flows through R1/R2 divider
    gpio_set_direction((gpio_num_t)BAT_EN_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)BAT_EN_PIN, LOW);
    DEBUG_PRINTLN(F("[BATTERY] Divider enabled"));
    vTaskDelay(pdMS_TO_TICKS(1));  // Allow divider to settle before sampling

    // ── Step 4: Take 16 samples 2 ms apart 
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) {
        sum += adc1_get_raw(BAT_ADC_CHANNEL);
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    // ── Step 5: Disable voltage divider 
    // Return BAT_EN_PIN to INPUT (high-Z) → 0 µA leakage during sleep
    gpio_set_direction((gpio_num_t)BAT_EN_PIN, GPIO_MODE_INPUT);
    DEBUG_PRINTLN(F("[BATTERY] Divider disabled"));

    // ── Step 6: Convert averaged raw ADC value to battery voltage
    uint32_t adc_mv = esp_adc_cal_raw_to_voltage(sum / 16, &adc_chars);
    uint32_t raw_mv = (uint32_t)(adc_mv * DIVIDER_SCALE);  // Vbat = Vadc × 2

    // ── Step 7: Sanity check 
    // Out-of-range reading (ADC glitch, open circuit): discard raw_mv
    // but do NOT return — fall through so the EMA and flags are still
    // updated from the last valid RTC-retained filtered value.
    if (raw_mv < BAT_MV_MIN || raw_mv > BAT_MV_MAX) {
        DEBUG_PRINTF("[BATTERY] Reading out of range (%u mV) — ignored\n", raw_mv);
        return;
    }

    // ── Step 8: Cold boot detection 
    // On power-on the RTC filter may be uninitialised (UINT32_MAX) or
    // stale from a previous charge cycle; seed it directly instead of
    // blending with a meaningless old value.
    esp_reset_reason_t reason = esp_reset_reason();
    bool cold_boot = (reason == ESP_RST_POWERON  ||
                      reason == ESP_RST_BROWNOUT ||
                      reason == ESP_RST_UNKNOWN);

    // ── Step 9: Exponential moving average (α ≈ 0.1)
    // new = (old × 9 + raw) / 10
    // Seed on first boot or cold boot; blend on all subsequent wakes.
    if (bat_mv_filtered == UINT32_MAX || cold_boot)
        bat_mv_filtered = raw_mv;          // Seed — first valid reading
    else
        bat_mv_filtered = (bat_mv_filtered * 9 + raw_mv) / 10;

    // ── Step 10: Update RTC flags and RAM mirror
    // The UINT32_MAX guard is theoretically unreachable after step 9
    // (raw_mv is uint32_t and cannot equal UINT32_MAX after ADC conversion)
    // but is preserved as a defensive check matching the original design.
    if (bat_mv_filtered != UINT32_MAX) {
        bat_low      = (bat_mv_filtered <= BAT_LOW_MV);
        isBatteryOK  = !bat_low;
        DEBUG_PRINTF("[BATTERY] %u mV | low: %d",
                     bat_mv_filtered, bat_low);
    } else {
        DEBUG_PRINTLN("[BATTERY] Filter uninitialised — flags not updated");
    }
}
//==============================================================================
// activate_led
//==============================================================================
// Purpose:
//   Illuminate the status LED immediately and (re)start the one-shot
//   led_timer so the LED extinguishes automatically after LED_TIMER_MS
//   milliseconds via led_off_callback().
//
// Behavior:
//   1. Set external LED pin HIGH
//   2. In DEBUG builds, mirror state on the built-in LED
//   3. If led_timer is already active (e.g. rapid button presses),
//      stop it before restarting to extend the on-time from now
//   4. Start led_timer — led_off_callback() will extinguish the LED
//
// Use Case:
//   - Called on any user interaction or system event requiring a brief
//     LED pulse (button press, battery warning flash, status indication)
//
// Notes:
//   - Stopping and restarting an active timer extends the on-time rather
//     than allowing it to expire mid-sequence
//   - Built-in LED mirroring is compiled out in release builds
//==============================================================================
void activate_led() {
    // Turn on external LED immediately
    ledPinState = ledPinON;
    gpio_set_level((gpio_num_t)ledPin, ledPinState);
#ifdef DEBUG
    INBUILD_LED_PIN_STATE = INBUILD_LED_PIN_ON;
    gpio_set_level((gpio_num_t)INBUILD_LED_PIN, INBUILD_LED_PIN_STATE);
#endif

    // (Re)start one-shot timer — stops first if already counting down
    if (xTimerIsTimerActive(led_timer)) {
        xTimerStop(led_timer, 0);
    }
    xTimerStart(led_timer, 0);
}

#ifdef DEEP_SLEEP
//==============================================================================
// enterDeepSleep
//==============================================================================
// Purpose:
//   Shut down all non-essential peripherals and enter ESP32 deep sleep,
//   reducing standby current to µA level. The device wakes on any button
//   press via the EXT1 multi-pin wake source.
//
// Behavior:
//   1. Stop and delete the LED one-shot timer to prevent led_off_callback()
//      firing during or after sleep entry
//   2. Re-enable RTC pull-ups on every wake pin so lines are held HIGH
//      while the GPIO matrix is powered down during deep sleep
//   3. Arm EXT1 wake source with wakeupMask (built by setDeepSleepMask());
//      any pin going LOW wakes the device
//   4. In DEBUG builds: flush the serial TX buffer, allow USB CDC to drain,
//      then close the serial port cleanly
//   5. Fully deinitialise the wireless stack in order:
//        - btStop()                      — stop Bluetooth
//        - esp_now_deinit()              — stop ESP-NOW
//        - esp_wifi_stop/deinit()        — stop and release Wi-Fi driver
//        - esp_wifi_set_storage(RAM)     — prevent Wi-Fi NVS retention
//        - WiFi.mode(WIFI_OFF)           — disable Arduino Wi-Fi layer
//   6. In release builds: delete all UART drivers to eliminate UART leakage
//   7. Call esp_deep_sleep_start() — does not return
//
// Use Case:
//   - Called after an inactivity timeout or explicit sleep request to
//     conserve battery between user interactions
//
// Notes:
//   - esp_deep_sleep_start() alone does not guarantee the radio is fully
//     powered off if the stack was not cleanly stopped; explicit deinit
//     is required
//   - RTC pull-ups must be re-armed here because they are not automatically
//     restored after a deep-sleep wake cycle
//   - UART drivers are only deleted in release builds; DEBUG builds rely
//     on Serial remaining available up to the moment of sleep entry
//==============================================================================
void enterDeepSleep() {
    DEBUG_PRINTLN(F("😴 Entering deep sleep..."));

    // Clean up the LED timer before the scheduler is suspended
    if (led_timer != NULL) {
        xTimerStop(led_timer, 0);
        xTimerDelete(led_timer, 0);
        led_timer = NULL;
    }

    // Ensure RTC pull-ups are active on every wake pin while GPIO matrix is off
    for (int i = 0; i < buttonCount; i++) {
        rtc_gpio_pullup_en((gpio_num_t)allButtons[i]);
        rtc_gpio_pulldown_dis((gpio_num_t)allButtons[i]);
    }

    // Arm EXT1 wake source — any button LOW will wake the device
    esp_sleep_enable_ext1_wakeup(wakeupMask, ESP_EXT1_WAKEUP_ANY_LOW);

#ifdef DEBUG
    Serial.flush();                    // Drain TX buffer before serial is stopped
    vTaskDelay(pdMS_TO_TICKS(100));    // Small margin for USB CDC to flush
    Serial.end();                      // Close serial port cleanly
#endif

    // Deinitialise wireless stack (radio must be fully stopped before sleep)
    btStop();                        // Stop Bluetooth
    esp_now_deinit();                // Stop ESP-NOW
    esp_wifi_stop();                 // Stop Wi-Fi driver
    esp_wifi_deinit();               // Deinit Wi-Fi
    esp_wifi_set_storage(WIFI_STORAGE_RAM);  // Prevent Wi-Fi NVS retention
    WiFi.mode(WIFI_OFF);             // Fully disable Arduino Wi-Fi layer
#ifndef DEBUG
    // --- Disable all UARTs in production ---
    uart_driver_delete(UART_NUM_0);
    uart_driver_delete(UART_NUM_1);
    uart_driver_delete(UART_NUM_2);
#endif
    esp_deep_sleep_start();            // Does not return
}
#endif  // DEEP_SLEEP

//==============================================================================
// buttonTask
//==============================================================================
// Purpose:
//   FreeRTOS task (core 0) that polls all button inputs every TASK_DELAY_MS
//   milliseconds and translates presses into ESP-NOW broadcast commands,
//   with progressive dimming, debounced repeat, and inactivity sleep.
//
// Behavior:
//   ON Buttons — progressive dimming:
//     1. First LOW detection initialises a dim cycle: dimActive[i] set,
//        dimValue[i] and dimStep[i] reset to 0, hold start time recorded
//     2. While held, dim level advances 10% per second elapsed
//        (stepNow = held_ms / 1000); a broadcast is sent each time stepNow
//        exceeds the last recorded step so the slave updates in real time
//     3. On release, one final broadcast is sent with the settled dim value
//     4. Dim wraps: 0 → 10 → ... → 100 → 0 (via % 110)
//
//   OFF Buttons — debounced repeat:
//     1. An OFF command is sent when the button is held and at least
//        HOLD_DELAY_MS ms have elapsed since the last send for that button
//     2. Handles both single press (large initial timeElapsed) and sustained
//        hold (repeats every HOLD_DELAY_MS); no separate debounce needed
//
//   GROUP Buttons — same hold-repeat logic as OFF buttons:
//     1. groupButtons[0] LOW → broadcast group ON (button 0, group true)
//     2. groupButtons[1] LOW → broadcast group OFF (button 0, group true)
//
//   Inactivity / sleep (DEEP_SLEEP builds only):
//     1. Any button activity resets lastActivityTime and starts the countdown
//     2. If INACTIVITY_TIMEOUT_MS elapses after countdown began with no
//        activity, or if no button was ever pressed since setup(), call
//        enterDeepSleep()
//
// Use Case:
//   - Primary input handler; translates all physical button events into
//     ESP-NOW commands directed at the currently selected unit bank
//
// Notes:
//   - selectorOffset (getSelectorIndex() × 4) maps the 4 physical buttons
//     to the correct unit numbers for the active bank (1–4, 5–8, 9–12, 13–16)
//   - DEBOUNCE_MS is defined but not separately applied; the HOLD_DELAY_MS
//     window (500 ms) is sufficient to suppress contact bounce
//   - Deep-sleep logic is compiled out in non-DEEP_SLEEP builds
//
// Parameters:
//   pvParameters  — unused FreeRTOS task parameter
//==============================================================================
void buttonTask(void *pvParameters) {
    uint64_t timeElapsed = 0;
    DEBUG_PRINTLN(F("[BUTTON TASK] Monitoring started"));

    for (;;) {
        bool anyPressed = false;
        uint64_t currentTime    = xTaskGetTickCount() * portTICK_PERIOD_MS;
        uint8_t  selectorOffset = getSelectorIndex() * 4;

        // ── ON Buttons: progressive dimming ──────────────────────────
        for (int i = 0; i < 4; i++) {
            if (gpio_get_level((gpio_num_t)onButtons[i]) == LOW) {
                anyPressed = true;

                if (!dimActive[i]) {
                    // Button just pressed — initialise dim state
                    pressStartTime[i] = currentTime;
                    dimActive[i]  = true;
                    dimValue[i]   = 0;
                    dimStep[i]    = 0;
                    DEBUG_PRINTF(" ⓘ ON[%d] pressed — dim cycle started\n", i + 1);
                } else {
                    // Button held — advance dim level every full second
                    unsigned long held = currentTime - pressStartTime[i];
                    uint8_t stepNow = held / 1000;          // One step per second
                    if (stepNow > dimStep[i]) {
                        dimStep[i]  = stepNow;
                        dimValue[i] = (dimValue[i] + 10) % 110;  // 0→10→...→100→0
                        DEBUG_PRINTF(" ⓘ Unit %d dim → %d%%\n", selectorOffset + i + 1, dimValue[i]);
                        broadcastSlave(selectorOffset + i + 1, true, false, dimValue[i]);
                    }
                }
            } else if (dimActive[i]) {
                // Button released — send final settled dim level
                DEBUG_PRINTF(" ⓘ ON[%d] released — final dim %d%%\n", i + 1, dimValue[i]);
                broadcastSlave(selectorOffset + i + 1, true, false, dimValue[i]);
                dimActive[i] = false;
            }
        }

        // ── OFF Buttons: debounced repeat ─────────────────────────────
        for (int i = 0; i < 4; i++) {
            if (gpio_get_level((gpio_num_t)offButtons[i]) == LOW) {
                timeElapsed = currentTime - lastOffPressTime[i];
                // Fire immediately on first press (timeElapsed will be large);
                // repeat every HOLD_DELAY_MS while held
                if (timeElapsed > HOLD_DELAY_MS) {
                    anyPressed = true;
                    DEBUG_PRINTF(" ⓘ OFF[%d] → Unit %d OFF\n", i + 1, selectorOffset + i + 1);
                    broadcastSlave(selectorOffset + i + 1, false, false);
                    lastOffPressTime[i] = currentTime;  // Reset repeat timer
                }
            }
        }

        // ── GROUP Buttons ─────────────────────────────────────────────
        if (gpio_get_level((gpio_num_t)groupButtons[0]) == LOW) {
            timeElapsed = currentTime - lastGroupPressTime[0];
            if (timeElapsed > HOLD_DELAY_MS) {
                anyPressed = true;
                DEBUG_PRINTLN(" ⓘ GROUP ON pressed");
                broadcastSlave(0, true, true);
                lastGroupPressTime[0] = currentTime;
            }
        } else if (gpio_get_level((gpio_num_t)groupButtons[1]) == LOW) {
            timeElapsed = currentTime - lastGroupPressTime[1];
            if (timeElapsed > HOLD_DELAY_MS) {
                anyPressed = true;
                DEBUG_PRINTLN(" ⓘ GROUP OFF pressed");
                broadcastSlave(0, false, true);
                lastGroupPressTime[1] = currentTime;
            }
        }

        // ── Activity tracking & inactivity sleep ──────────────────────
        if (anyPressed) {
            lastActivityTime = currentTime;
            if (!countdownStarted) {
                setupTime        = currentTime;
                countdownStarted = true;
                DEBUG_PRINTLN("⏱️ Activity detected — inactivity timer started");
            }
            activate_led();
        }
#ifdef DEEP_SLEEP
        else if (countdownStarted &&
                 (currentTime - lastActivityTime) > INACTIVITY_TIMEOUT_MS) {
            DEBUG_PRINTLN("ⓘ Inactivity timeout — entering deep sleep");
            enterDeepSleep();
        } else if (!countdownStarted &&
                   (currentTime - setupTime) > INACTIVITY_TIMEOUT_MS) {
            DEBUG_PRINTLN("ⓘ No activity since startup — entering deep sleep");
            enterDeepSleep();
        }
#endif

        vTaskDelay(pdMS_TO_TICKS(TASK_DELAY_MS));  // Yield to other tasks / light sleep
    }
}

#ifdef DEEP_SLEEP
//==============================================================================
// processWakeTriggers
//==============================================================================
// Purpose:
//   Resolve the EXT1 wake-up trigger mask captured at deep-sleep wake and
//   fire the appropriate ESP-NOW broadcast command for each button that
//   caused the wake event.
//
// Behavior:
//   1. Read selectorOffset from getSelectorIndex() to map physical buttons
//      to the correct unit numbers for the active bank
//   2. Iterate over all set bits in wakeTriggerMask (LSB-first via
//      __builtin_ctzll()); clear each bit after processing
//   3. For each wake GPIO, match against onButtons, offButtons, and
//      groupButtons arrays and fire the corresponding broadcastSlave() call:
//        - onButtons[i]     → unit (selectorOffset + i + 1) ON,  dim 0
//        - offButtons[i]    → unit (selectorOffset + i + 1) OFF
//        - groupButtons[0]  → group ON  (button 0, group true)
//        - groupButtons[1]  → group OFF (button 0, group true)
//   4. Update lastActivityTime so the inactivity countdown starts from now
//   5. Call activate_led() to provide visual feedback on wake
//
// Use Case:
//   - Called once after deep-sleep wake, before buttonTask() begins polling
//   - Ensures the button press that triggered the wake is not silently lost
//
// Notes:
//   - wakeTriggerMask is a snapshot of pins that were LOW at wake time;
//     GPIO levels are not re-read here as buttons may have been released
//     in the µs between wake-up and execution
//   - Multiple simultaneous button presses are all resolved in a single pass
//   - countdownStarted is not set here; buttonTask() handles that on its
//     first iteration after wake
//==============================================================================
void processWakeTriggers() {
    DEBUG_PRINTF("\n⚡ Processing wake triggers: 0x%llX\n", wakeTriggerMask);

    uint8_t  selectorOffset = getSelectorIndex() * 4;
    uint64_t mask = wakeTriggerMask;

    while (mask) {
        // Extract lowest set bit → GPIO number that caused this wake event
        gpioNum = __builtin_ctzll(mask);
        mask &= ~(1ULL << gpioNum);  // Clear processed bit

        DEBUG_PRINTF("  ⓘ Wake GPIO: %d\n", gpioNum);

        // Match against ON buttons
        for (int i = 0; i < 4; i++) {
            if (gpioNum == onButtons[i]) {
                DEBUG_PRINTF("   → Unit %d ON (dim=0)\n", selectorOffset + i + 1);
                broadcastSlave(selectorOffset + i + 1, true, false, 0);
                break;
            }
        }

        // Match against OFF buttons
        for (int i = 0; i < 4; i++) {
            if (gpioNum == offButtons[i]) {
                DEBUG_PRINTF("   → Unit %d OFF\n", selectorOffset + i + 1);
                broadcastSlave(selectorOffset + i + 1, false, false);
                break;
            }
        }

        // Match against GROUP buttons
        if (gpioNum == groupButtons[0]) {
            DEBUG_PRINTLN("   → GROUP ON");
            broadcastSlave(0, true, true);
        } else if (gpioNum == groupButtons[1]) {
            DEBUG_PRINTLN("   → GROUP OFF");
            broadcastSlave(0, false, true);
        }
    }

    // Mark activity so inactivity countdown starts from this moment
    lastActivityTime = xTaskGetTickCount() * portTICK_PERIOD_MS;
    activate_led();
}
#endif  // DEEP_SLEEP
//==============================================================================
// setGPIOs
//==============================================================================
// Purpose:
//   Configure every GPIO pin to its correct mode, pull resistor, and initial
//   output level. Called once in setup() before any peripheral is initialised.
//
// Behavior:
//   Selector pins (39, 40, 41, 42):
//     1. Configure all selector pins as INPUT_PULLUP (active LOW; switch
//        connects selected pin to GND)
//     2. Override pin 39 (GPIO_NONE) to floating INPUT — internal pull-up is
//        unreliable on this JTAG pin; selector logic treats its absence as
//        position 0 (units 1–4)
//
//   Unused non-RTC pins:
//     3. Configure as floating INPUT to prevent leakage current through
//        inadvertently driven output pins
//
//   Unused RTC pins:
//     4. Call rtc_gpio_isolate() to disconnect from both the GPIO matrix and
//        the RTC domain, minimising deep-sleep current draw
//
//   External LED (GPIO45):
//     5. Configure as OUTPUT, initialised OFF
//
//   Built-in LED (GPIO48, DEBUG builds only):
//     6. Configure as OUTPUT, initialised OFF
//
//   Battery enable pin (GPIO46 / BAT_EN_PIN):
//     7. Configure as INPUT (high-Z); measureBattery() temporarily drives it
//        OUTPUT LOW to enable the voltage divider during sampling
//
// Use Case:
//   - Single call at startup ensures all pins are in a known state before
//     ESP-NOW, ADC, or button polling is initialised
//
// Notes:
//   - RTC pin isolation persists across deep sleep; pins remain isolated on
//     wake unless explicitly reconfigured
//   - BAT_EN_PIN must remain INPUT by default to eliminate divider leakage
//     during normal operation and deep sleep
//   - Built-in LED configuration is compiled out in release builds
//==============================================================================
void setGPIOs() {
    // ── Selector pins ─────────────────────────────────────────────────
    for (uint8_t pin : selectorPins) {
        gpio_reset_pin((gpio_num_t)pin);
        gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)pin, GPIO_PULLUP_ONLY);
    }
    // Pin 39 has unreliable internal pull-up (JTAG pin) — force floating
    gpio_reset_pin((gpio_num_t)GPIO_NONE);
    gpio_set_direction((gpio_num_t)GPIO_NONE, GPIO_MODE_INPUT);
    gpio_set_pull_mode((gpio_num_t)GPIO_NONE, GPIO_FLOATING);

    DEBUG_PRINT(F(" - Unit selector index: "));
    DEBUG_PRINTLN(getSelectorIndex());

    // ── Unused non-RTC pins — floating input to prevent leakage ───────
    for (int pin : unusedNonRTCPins) {
        gpio_reset_pin((gpio_num_t)pin);
        gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)pin, GPIO_FLOATING);
    }

    // ── Unused RTC pins — fully isolated for minimal sleep current ─────
    for (int pin : unusedRTCPins) {
        rtc_gpio_isolate((gpio_num_t)pin);
    }

    // ── External LED (GPIO45) — output, start OFF ─────────────────────
    ledPinState = ledPinOFF;
    gpio_reset_pin((gpio_num_t)ledPin);
    gpio_set_direction((gpio_num_t)ledPin, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)ledPin, ledPinState);
    DEBUG_PRINTF(" - External LED: %s\n", ledPinState == ledPinON ? "ON" : "OFF");

#ifdef DEBUG
    // ── Built-in LED (GPIO48, debug only) — output, start OFF ─────────
    INBUILD_LED_PIN_STATE = INBUILD_LED_PIN_OFF;
    gpio_reset_pin((gpio_num_t)INBUILD_LED_PIN);
    gpio_set_direction((gpio_num_t)INBUILD_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)INBUILD_LED_PIN, INBUILD_LED_PIN_STATE);
    DEBUG_PRINTF(" - Built-in LED: %s\n", INBUILD_LED_PIN_STATE == INBUILD_LED_PIN_ON ? "ON" : "OFF");
#endif

    // ── Battery enable pin (GPIO46) — high-Z input at startup ─────────
    // measureBattery() will drive it LOW only during sampling
    gpio_reset_pin((gpio_num_t)BAT_EN_PIN);
    gpio_set_direction((gpio_num_t)BAT_EN_PIN, GPIO_MODE_INPUT);
}

//==============================================================================
// setRTCInternal
//==============================================================================
// Purpose:
//   Apply internal pull-up resistors to all button pins in both the GPIO
//   matrix and the RTC domain, ensuring clean logic levels at rest and
//   reliable EXT1 wake behaviour during deep sleep.
//
// Behavior:
//   For each pin in usedRTCPins:
//     1. Reset pin to default state via gpio_reset_pin()
//     2. Configure as INPUT
//     3. Enable GPIO-matrix pull-up (active during normal operation)
//     4. Enable RTC-domain pull-up (active during deep sleep)
//     5. Explicitly disable RTC pull-down to prevent contention
//
// Use Case:
//   - Called once in setup() to prepare all button pins for both normal
//     polling (buttonTask) and deep-sleep wake (EXT1 trigger)
//
// Notes:
//   - RTC-domain pull-ups are essential during deep sleep; the main GPIO
//     matrix is powered down and without RTC pull-ups the wake pins would
//     float, risking spurious wake events
//   - Buttons are active LOW: a press shorts the pin to GND; the pull-up
//     holds the line HIGH at rest for a clean LOW edge on press
//   - Both pull-up layers must be set independently; gpio_set_pull_mode()
//     does not configure the RTC domain
//==============================================================================
void setRTCInternal() {
    for (uint8_t pin : usedRTCPins) {
        gpio_reset_pin((gpio_num_t)pin);
        gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)pin, GPIO_PULLUP_ONLY);  // GPIO-matrix pull-up
        rtc_gpio_pullup_en((gpio_num_t)pin);                    // RTC-domain pull-up (active during sleep)
        rtc_gpio_pulldown_dis((gpio_num_t)pin);                 // Ensure pull-down is off
    }
}

#ifdef DEEP_SLEEP
//==============================================================================
// setDeepSleepMask
//==============================================================================
// Purpose:
//   Build the 64-bit EXT1 bitmask that tells the RTC controller which GPIO
//   pins to monitor as wake sources during deep sleep.
//
// Behavior:
//   1. OR in all 4 ON button GPIO numbers
//   2. OR in all 4 OFF button GPIO numbers
//   3. OR in both GROUP button GPIO numbers
//
// Use Case:
//   - Called once in setup() before esp_sleep_enable_ext1_wakeup() so that
//     any button press from any position wakes the device
//   - wakeupMask is later passed directly to esp_sleep_enable_ext1_wakeup()
//     in enterDeepSleep()
//
// Notes:
//   - Must be called after all button pin arrays are fully defined
//   - Each bit position in the mask corresponds to its GPIO number;
//     bit N set → GPIO N monitored as a wake source
//==============================================================================
void setDeepSleepMask() {
    for (int i = 0; i < 4; i++) wakeupMask |= (1ULL << onButtons[i]);
    for (int i = 0; i < 4; i++) wakeupMask |= (1ULL << offButtons[i]);
    for (int i = 0; i < 2; i++) wakeupMask |= (1ULL << groupButtons[i]);
}
#endif  // DEEP_SLEEP

//==============================================================================
// optimizeCPUFrequency
//==============================================================================
// Purpose:
//   Reduce the CPU clock from the Arduino default (240 MHz) to 80 MHz,
//   saving approximately 50–70% of core dynamic power with no functional
//   impact for this application.
//
// Behavior:
//   1. Call setCpuFrequencyMhz(80) to apply the reduced clock
//   2. Log the confirmed active frequency via getCpuFrequencyMhz()
//
// Use Case:
//   - Called once in setup() before any peripheral initialisation
//   - Button polling, ESP-NOW transmission, and FreeRTOS scheduling all
//     fit comfortably within 80 MHz throughput
//
// Notes:
//   - 40 MHz is the next stable reduction if lower power is required;
//     verify that WiFi / ESP-NOW initialises correctly at that frequency
//     before deploying
//==============================================================================
void optimizeCPUFrequency() {
    DEBUG_PRINTLN(F("[CPU] Reducing frequency for battery saving"));
    setCpuFrequencyMhz(80);
    DEBUG_PRINTF(" - CPU frequency: %d MHz\n", getCpuFrequencyMhz());
}

//==============================================================================
// disableUnusedPeripherals
//==============================================================================
// Purpose:
//   Power down hardware peripherals not required by this application to
//   reduce idle current draw.
//
// Behavior:
//   1. Disable Bluetooth via btStop() — always applied, saves ~20 mA;
//      this application is ESP-NOW only and Bluetooth is never needed
//   2. In production builds only: delete UART0, UART1, and UART2 drivers
//      to release their peripheral clock gates
//   3. Uninstall the USB Serial/JTAG driver
//
// Use Case:
//   - Called once in setup() after Serial is initialised (DEBUG builds)
//     to shed all peripherals not involved in ESP-NOW or button handling
//
// Notes:
//   - UART0 is retained in DEBUG builds as it is used by Serial / USB-CDC;
//     in production Serial.begin() is never called so all three UART
//     drivers are safe to delete
//   - uart_driver_delete() is safe to call even if the driver was never
//     explicitly installed, provided it has not already been deleted
//   - ADC power-off and brown-out detector disable are available as
//     optional further reductions; validate on target hardware before enabling
//==============================================================================
void disableUnusedPeripherals() {
    DEBUG_PRINTLN(F("[PERIPHERALS] Disabling unused peripherals"));

    // Bluetooth — always disabled (saves ~20 mA)
    btStop();
    DEBUG_PRINTLN(F(" - Bluetooth disabled"));

#ifndef DEBUG
    // Production only: release UART0, UART1 and UART2 clock gates
    uart_driver_delete(UART_NUM_0);
    uart_driver_delete(UART_NUM_1);
    uart_driver_delete(UART_NUM_2);
#endif
    // --- USB Serial/JTAG ---
    usb_serial_jtag_driver_uninstall();
}

// ============================================================================
//                       DEBUG HELPERS
// ============================================================================
#ifdef DEEP_SLEEP
#ifdef DEBUG

//==============================================================================
// print_GPIO_wake_up
//==============================================================================
// Purpose:
//   Log the GPIO number that triggered the most recent EXT1 deep-sleep
//   wake event to the serial console.
//
// Behavior:
//   1. Read the EXT1 wake status bitmask via esp_sleep_get_ext1_wakeup_status()
//   2. Convert bitmask to GPIO number: GPIO = log2(mask) = log(mask) / log(2)
//   3. Print the result to Serial
//
// Use Case:
//   - Called in setup() after a deep-sleep wake to confirm which pin
//     triggered the event during debug sessions
//
// Notes:
//   - Only the single lowest set bit is reported; for full multi-pin wake
//     handling use processWakeTriggers() instead
//   - Compiled out in production builds as it depends on Serial being active
//==============================================================================
void print_GPIO_wake_up() {
    GPIO_reason = esp_sleep_get_ext1_wakeup_status();
    DEBUG_PRINT(F(" - Wake GPIO: "));
    Serial.println((log(GPIO_reason)) / log(2), 0);  // Bitmask → GPIO number
}

//==============================================================================
// print_wakeup_reason
//==============================================================================
// Purpose:
//   Log a human-readable description of the current reset or deep-sleep
//   wake cause to the serial console. For EXT1 events, also identifies
//   the specific wake pin via print_GPIO_wake_up().
//
// Behavior:
//   1. Read wake cause via esp_sleep_get_wakeup_cause()
//   2. Log the numeric cause code
//   3. Switch on cause and print a descriptive label:
//        ESP_SLEEP_WAKEUP_EXT0      — single RTC_IO pin
//        ESP_SLEEP_WAKEUP_EXT1      — RTC_CNTL multi-pin; calls print_GPIO_wake_up()
//        ESP_SLEEP_WAKEUP_TIMER     — timer expiry
//        ESP_SLEEP_WAKEUP_TOUCHPAD  — capacitive touchpad
//        ESP_SLEEP_WAKEUP_ULP       — ULP co-processor
//        default                    — not a deep-sleep wake (cold boot or reset)
//
// Use Case:
//   - Called at the top of setup() to confirm sleep/wake cycles are
//     functioning correctly during development
//
// Notes:
//   - Compiled only when both DEBUG and DEEP_SLEEP are defined
//   - Provides no runtime behaviour beyond serial logging; safe to call
//     on cold boot (default case handles non-sleep resets cleanly)
//==============================================================================
void print_wakeup_reason() {
    esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
    DEBUG_PRINTF("[WAKEUP] Cause code: %d\n", wakeup_reason);

    switch (wakeup_reason) {
        case ESP_SLEEP_WAKEUP_EXT0:
            DEBUG_PRINTLN(F(" - EXT0: single RTC_IO pin"));
            break;
        case ESP_SLEEP_WAKEUP_EXT1:
            DEBUG_PRINTLN(F(" - EXT1: RTC_CNTL multi-pin"));
            print_GPIO_wake_up();
            break;
        case ESP_SLEEP_WAKEUP_TIMER:
            DEBUG_PRINTLN(F(" - Timer"));
            break;
        case ESP_SLEEP_WAKEUP_TOUCHPAD:
            DEBUG_PRINTLN(F(" - Touchpad"));
            break;
        case ESP_SLEEP_WAKEUP_ULP:
            DEBUG_PRINTLN(F(" - ULP co-processor"));
            break;
        default:
            DEBUG_PRINTF(" - Not a deep sleep wake (reason %d)\n", wakeup_reason);
            break;
    }
}

#endif  // DEBUG
#endif  // DEEP_SLEEP

// ============================================================================
//                                    MAIN PROGRAM
// ============================================================================

//==============================================================================
// setup
//==============================================================================
// Purpose:
//   One-time system initialisation executed on every power-on and every
//   deep-sleep wake-up (ESP32 re-executes setup() after EXT1 wake).
//
// Behavior:
//   1.  Serial (DEBUG builds): initialise at 115200 baud; delay 2 s for
//       USB-CDC / serial monitor to connect
//   2.  Power optimisations: reduce CPU frequency and disable unused
//       peripherals before anything else runs at full power
//   3.  LED timer: create one-shot xTimer (LED_TIMER_MS) before any call
//       to activate_led() — e.g. processWakeTriggers()
//   4.  Inactivity tracking: seed setupTime and clear countdownStarted
//   5.  NVS: open "session" namespace, run checkVersion() to verify
//       firmware compatibility, then restore sequenceNumber
//   6.  GPIO configuration: setGPIOs() then setRTCInternal() — must
//       precede WiFi init to define all pin states first
//   7.  Device identity: getMacIDs() restores masterID and masterHashBasis
//       into RAM before setupESPNOW() logs them
//   8.  Wireless stack: setupWiFi() then setupESPNOW()
//   9.  Battery: measureBattery() — ADC pins now configured by setGPIOs()
//   10. Deep sleep (DEEP_SLEEP builds only):
//         a. Build and arm EXT1 wake mask via setDeepSleepMask()
//         b. Capture wake_reason and wakeTriggerMask before anything
//            can overwrite the RTC status registers
//         c. Cold start (ESP_SLEEP_WAKEUP_UNDEFINED): call enterDeepSleep()
//            immediately — no button was pressed, conserve power
//   11. Launch buttonTask on core 0 (stack 4096, priority 1)
//   12. Deep sleep (DEEP_SLEEP builds only):
//         - EXT1 wake (ESP_SLEEP_WAKEUP_EXT1): call processWakeTriggers()
//           to fire ESP-NOW commands for the buttons pressed at wake
//   13. Reset inactivity countdown from post-wake setup completion
//
// Use Case:
//   - Entry point for all boot paths: cold start, deep-sleep wake, and
//     firmware-version-mismatch restart triggered by checkVersion()
//
// Notes:
//   - WiFi stack and buttonTask both run on core 0; workload is light
//     enough that no core pinning conflict has been observed
//   - wakeTriggerMask must be captured before buttonTask launches, as
//     FreeRTOS scheduling could otherwise delay the read
//   - Cold-start deep sleep entry occurs before buttonTask is created;
//     enterDeepSleep() does not return
//==============================================================================
void setup() {
#ifdef DEBUG
    Serial.begin(115200);
    vTaskDelay(pdMS_TO_TICKS(2000));  // Wait for USB-CDC / serial monitor to connect
#endif

    // Apply power optimisations before anything else runs at full power
    optimizeCPUFrequency();
    disableUnusedPeripherals();

    // One-shot timer for LED auto-off (must exist before activate_led() is called)
    led_timer = xTimerCreate(
        "led_timer",
        pdMS_TO_TICKS(LED_TIMER_MS),
        pdFALSE,          // One-shot (not auto-reload)
        (void *)0,
        led_off_callback
    );

    // Inactivity countdown initialised here; reset again after task launch
    setupTime        = xTaskGetTickCount();
    countdownStarted = false;

    // Open NVS namespace and verify firmware version compatibility
    prefs.begin("session", false);
    checkVersion();

    // Restore sequence number from NVS (persisted by broadcastSlave)
    sequenceNumber = prefs.getULong64("seq", 0);

#ifdef DEBUG
    DEBUG_PRINTLN(F("\n! ESP32-S3 Master — Broadcast Sender starting"));
    DEBUG_PRINTF(" - Firmware: v%s\n", version.c_str());
    DEBUG_PRINTF(" - Sequence: %llu\n", sequenceNumber);
#ifdef DEEP_SLEEP
    print_wakeup_reason();
#endif
#endif

    // Configure all GPIOs (must precede WiFi to define pin states first)
    setGPIOs();
    setRTCInternal();

    // Restore device identity into RAM
    getMacIDs();

    // Initialise wireless stack
    setupWiFi();
    setupESPNOW();

    // Sample battery voltage (ADC pins now configured by setGPIOs)
    measureBattery();

#ifdef DEEP_SLEEP
    // Build and arm the EXT1 wake-up bitmask
    setDeepSleepMask();
    esp_sleep_enable_ext1_wakeup(wakeupMask, ESP_EXT1_WAKEUP_ANY_LOW);

    DEBUG_PRINTLN(F("[SLEEP] Deep sleep enabled"));
    DEBUG_PRINTF(" - Inactivity timeout: %d s\n", INACTIVITY_TIMEOUT_MS / 1000);

    // Capture wake cause and trigger mask before anything can overwrite them
    esp_sleep_wakeup_cause_t wake_reason = esp_sleep_get_wakeup_cause();
    wakeTriggerMask = esp_sleep_get_ext1_wakeup_status();
    DEBUG_PRINTF(" - Wake reason: %d | Trigger mask: 0x%llX\n", wake_reason, wakeTriggerMask);

#ifdef DEBUG
    vTaskDelay(pdMS_TO_TICKS(500));  // Allow serial output to flush before potential sleep
#endif

    // Cold start: no button was pressed — go straight to deep sleep to save power
    if (wake_reason == ESP_SLEEP_WAKEUP_UNDEFINED) {
        DEBUG_PRINTLN(F("ⓘ Cold start — entering deep sleep"));
        enterDeepSleep();
    }
#endif  // DEEP_SLEEP

    // Launch button monitoring task on core 0
    xTaskCreatePinnedToCore(
        buttonTask,
        "buttonTask",
        4096,
        NULL,
        1,
        &buttonTaskHandle,
        0              // Core 0 (WiFi stack runs on core 0 too — acceptable for this workload)
    );

#ifdef DEEP_SLEEP
    // If woken by a button press, process it immediately before the task loop begins
    if (wake_reason == ESP_SLEEP_WAKEUP_EXT1) {
        processWakeTriggers();
    }
#endif

    // Reset inactivity countdown from this point (post-wake setup complete)
    countdownStarted = false;
    setupTime        = xTaskGetTickCount() * portTICK_PERIOD_MS;
}

//==============================================================================
// loop
//==============================================================================
// Purpose:
//   Yield the Arduino loop() task so the FreeRTOS idle task can execute
//   between iterations, enabling automatic light sleep when esp_pm is
//   configured.
//
// Notes:
//   - All application logic runs in buttonTask (core 0); loop() has no
//     functional role beyond yielding
//   - A tight spin here would starve the idle task and prevent light sleep
//     entry, unnecessarily increasing power consumption between button polls
//==============================================================================
void loop() {
    vTaskDelay(pdMS_TO_TICKS(100));  // Yield so idle task / light sleep can run
}
