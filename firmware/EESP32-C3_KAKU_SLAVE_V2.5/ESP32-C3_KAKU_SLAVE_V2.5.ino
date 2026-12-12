// =====================================================================
// =====================================================================
//                 KAKU SLAVE
// =====================================================================
// =====================================================================
// =====================================================================
// INCLUDES
// =====================================================================
// --- ESP-NOW & WiFi ---
#include "ESP32_NOW.h"          // ESP-NOW protocol
#include "WiFi.h"               // WiFi stack (required for ESP-NOW)
// --- Storage ---
#include <Preferences.h>        // NVS (non-volatile) key-value storage
// --- GPIO ---
#include "driver/gpio.h"        // Low-level GPIO driver (gpio_config, gpio_set_level)
// --- FreeRTOS ---
#include "freertos/FreeRTOS.h"  // FreeRTOS kernel
#include "freertos/task.h"      // Task creation and control
#include "freertos/timers.h"    // Software timers (reserved; hardware timers used instead)

// =====================================================================
// VERSION
// =====================================================================
const char version[] = "2.5";   // Increment on every feature change or bug fix
                                 // Mismatch with NVS triggers entry reset and restart
// =====================================================================
// DEBUG
// =====================================================================
// Uncomment to enable serial debug output; comment out for production builds
//#define DEBUG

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
// HARDWARE — GPIO PIN ASSIGNMENTS
// =====================================================================
#define BUTTON_PIN GPIO_NUM_0   // Control button — active LOW, internal pull-up
#define LED_PIN    GPIO_NUM_1   // Status LED     — active LOW (LOW = ON)
#define RELAY_PIN  GPIO_NUM_3   // Output relay   — active HIGH (HIGH = energised)

#ifdef DEBUG
  #define BLUE_LED_PIN GPIO_NUM_8  // Debug blue LED — mirrors LED_PIN, active LOW
#endif

// =====================================================================
// SYSTEM LIMITS
// =====================================================================
constexpr int maxEntries = 10;  // Maximum number of registered master devices
constexpr int maxUnits   = 10;  // Maximum unit assignments per master device

// =====================================================================
// STATE MACHINE
// =====================================================================
// Operating modes — transitions managed by changeState()
enum SystemState {
    OPERATIONAL,    // Normal operation: relay commands processed
    CONFIGURATION,  // Pairing mode: accepts new master/unit registrations
    RESET           // Factory reset: waiting for button confirmation
};

// Human-readable names — used by debug prints and changeState()
const char* stateNames[] = {
    "OPERATIONAL",
    "CONFIGURATION",
    "RESET"
};

// =====================================================================
// FEATURE FLAGS
// =====================================================================
bool isDimmable = false;        // true = hardware supports PWM dimming output

// =====================================================================
// ESP-NOW CONFIGURATION
// =====================================================================
#define ESPNOW_WIFI_CHANNEL 6   // Fixed channel — must match all masters and peers

uint8_t broadcastAddress[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; // All-nodes broadcast

// Populated in OnDataRecv() for each received frame
uint8_t *mac_addr;              // Pointer to sender MAC (from recv_info, valid only during callback)
char     macStr[18];            // Sender MAC as "AA:BB:CC:DD:EE:FF" string (debug use)

// =====================================================================
// ESP-NOW MESSAGE STRUCTURES
// =====================================================================

// Incoming control command — master → slave
typedef struct __attribute__((packed)) {
    char     masterID[13];      // Sender MAC as 12-char uppercase hex + null
    uint64_t scrambled_seq;     // FNV-1a scrambled sequence number (anti-replay)
    byte     unit;              // Target unit 1–16, or 0 for group command
    bool     unitState;         // Desired relay state: true = ON, false = OFF
    bool     group;             // true = group broadcast (all units respond)
    byte     dimValue;          // Brightness 0–100 % (ignored if !isDimmable)
} struct_message;

struct_message receivedData;    // Single reusable instance populated by OnDataRecv()

// Outgoing status broadcast — slave → all
typedef struct __attribute__((packed)){
    uint8_t msgId;              // Message type (see MSG* defines below)
    char    slaveID[13];        // This device's MAC as 12-char hex + null
    char    masterID[13];       // Target master MAC
    uint8_t unitNumber;         // Unit number associated with this status (0 = group)
    bool    slaveState;         // Reported relay state: true = ON, false = OFF
} espnow_update_message;

espnow_update_message updateMsg;

// =====================================================================
// ESP-NOW MESSAGE TYPE IDENTIFIERS
// =====================================================================
#define MSGSTA  0xFA    // Operational:    relay command status acknowledgement
#define MSGREG  0xFB    // Configuration:  master/unit registration successful
#define MSGDREG 0xFC    // Configuration / Operaitional:  master deregistration notification
#define MSGNOK  0xFD    // Configuration:  registration failed (no free slots)
#define MSGBAT  0xFE    // Operational:    master battery LOW warning (future use)

// =====================================================================
// CONFIGURATION DATA STRUCTURES
// =====================================================================

// Unit assignments for one master — up to maxUnits units per master
struct Combo {
    uint8_t unit[maxUnits] = {0};   // Unit numbers; 0 = unused slot
};

// Full master record stored in NVS and loaded into entries[]
struct masterEntry {
    char     masterID[13] = "XXXXXXXXXXXX"; // "XXXXXXXXXXXX" = unused slot sentinel
    uint64_t seq          = 0;              // Last accepted sequence number from this master
    bool     group        = false;          // true = this master uses group-mode commands
    Combo    combo;                         // Unit numbers assigned to this master
};

// =====================================================================
// NVS (NON-VOLATILE STORAGE)
// =====================================================================
Preferences  preferences;                       // NVS instance
const char*  preferencesNamespace = "slave";    // NVS namespace — isolates slave data

masterEntry  entries[maxEntries];               // RAM copy of all master records
                                                // Loaded from NVS at boot; written back on change

// =====================================================================
// ANTI-REPLAY SECURITY
// =====================================================================
uint64_t lastSeq       = 0;     // Last sequence number accepted from the current master
uint64_t decodedSeq    = 0;     // Output of decodeValidSequence() — validated sequence
uint64_t decodedRawSeq = 0;     // Output of decodeRawSequence()   — initial frame check

const int window        = 50;   // Acceptance window: only seq in (lastSeq, lastSeq+window] accepted
                                 // Smaller = stricter replay protection; larger = more tolerance
                                 // for out-of-order or delayed messages

// =====================================================================
// BROADCAST REDUNDANCY
// =====================================================================
const int sendBroadCntr  = 3;   // Number of times each status broadcast is repeated
const int sendBroadDelay = 100;// Delay (ms) between repeated broadcasts
                               // Total blocking time per call: sendBroadCntr × sendBroadDelay ms

// =====================================================================
// TIMING CONSTANTS
// =====================================================================
const uint32_t BLINK_INTERVAL_MS       = 500;   // CONFIGURATION mode LED blink period (ms)
const uint32_t ERROR_BLINK_INTERVAL_MS = 100;   // Error indication blink period (ms)
const uint32_t ERROR_BLINK_DURATION_MS = 10000; // Error indication total duration (ms)
const uint32_t RESET_BLINK_INTERVAL_MS = 200;   // RESET mode LED blink period (ms)
const uint32_t WATCHDOG_DURATION_S     = 15;    // Auto-return timeout for non-OPERATIONAL states (s)
                                                // Also used as long-press threshold for RESET entry
const uint32_t MASTER_ACK_TIMING       = 500;   // Use to togle LED and Relay acknowledgment                                             
// =====================================================================
// GLOBAL STATE — SYSTEM
// =====================================================================
volatile SystemState systemState   = OPERATIONAL; // Current operating mode
volatile uint32_t    stateVersion  = 0;           // Incremented on every state change
                                                   // Used to detect stale timer/button events
int   masterIx  = -1;           // Index of matched master in entries[] (-1 = not found)
int   unitIx    = -1;           // Index of matched unit within master  (-1 = not found)
bool  slaveGroup = false;       // Group flag copied from matched master entry

const byte defaultUnit = 0;     // Sentinel value for an unused unit slot

// =====================================================================
// GLOBAL STATE — BUTTON
// =====================================================================
bool          buttonPressed     = false;  // true while button is physically held down
unsigned long buttonPressStart  = 0;      // millis() timestamp when press began
uint32_t      buttonPressVersion = 0;     // stateVersion captured at press start
                                           // Used to discard button events after a state change

// =====================================================================
// GLOBAL STATE — TIMERS
// =====================================================================
// Hardware timers (esp_timer) — one-shot, callback-based
esp_timer_handle_t timerHandle               = nullptr; // Main state/watchdog timer
esp_timer_handle_t resetConfirmTimerHandle   = nullptr; // Reset confirmation window timer
esp_timer_handle_t externalConditionTimerHandle = nullptr; // Future: external trigger timer

// Volatile flags set by timer callbacks; polled and cleared in loop()
volatile bool     timerExpired        = false;  // Set by timerCallback()
volatile bool     resetConfirmExpired = false;  // Set by resetConfirmCallback()

// State version captured when each timer is started — used to discard stale callbacks
volatile uint32_t timerStartVersion   = 0;
volatile uint32_t resetConfirmVersion = 0;

// =====================================================================
// GLOBAL STATE — EXTERNAL CONDITION (future expansion)
// =====================================================================
bool     externalConditionConfirmed     = false;  // Placeholder for external trigger logic
uint32_t externalConditionStartVersion  = 0;      // State version at external event start

// =====================================================================
// LED TASK SYSTEM
// =====================================================================
// BlinkParams is heap-allocated and passed to ledBlinkTask(); freed inside the task
struct BlinkParams {
    uint32_t intervalMs;    // Toggle period (ms)
    uint32_t durationMs;    // Total on-time (0 = run indefinitely)
};

TaskHandle_t ledTaskHandle = nullptr;   // FreeRTOS task handle; nullptr = no blink task running

// =====================================================================
// FUNCTION DECLARATIONS
// =====================================================================

// --- NVS / Version ---
void     initializeEntries();                       // Reset all entries to defaults in RAM and NVS
void     saveVersion();                             // Write current firmware version string to NVS
void     checkVersion();                            // Compare stored vs current version; reset and restart on mismatch
void     saveEntriesToPreferences();                // Persist entire entries[] array to NVS
void     loadEntriesFromPreferences();              // Load entries[] array from NVS into RAM

// --- Master / Unit Management ---
bool hasAnyAssociations(int mIx);                   // Checks whether a master entry still has at least one active
int      findFreeMaster();                          // Find first unused master slot → index or -1
int      findFreeUnitInMaster(int masterIx);        // Find first unused unit slot in a master → index or -1
void     findMasterUnit(const char* searchID,       // Search for master+unit; sets masterIx, unitIx, slaveGroup
                        byte searchUnit);
int      findMasterIndex(const char* searchID);     // Find master index by ID string → index or -1
bool     unitExistsInMaster(int masterIx,           // Check if unit number already assigned to master
                            uint8_t unit);
void     deleteMaster(int index);                   // Remove master entry and clear all its units from NVS

// --- Message Processing ---
void     processReceivedMessage(const char* masterID,   // OPERATIONAL: validate and execute relay command
                                uint64_t scrambled_seq,
                                byte unitNumber,
                                bool unitState,
                                bool groupState,
                                byte dimValue);
bool     processMasterConfig(const char* receivedID,    // CONFIGURATION: register, update, or delete master/unit
                             uint64_t seq,
                             bool groupState,
                             uint8_t unitNumber,
                             bool unitState);

// --- ESP-NOW ---
void     OnDataRecv(const esp_now_recv_info_t *recv_info,   // ESP-NOW receive callback — validates and routes all frames
                    const uint8_t *incomingData, int len);
void     broadcastUpdateStatus(uint8_t msgId,               // Send redundant status broadcast to all peers
                               const char* masterID,
                               uint8_t unitNumber,
                               bool slaveState);

// --- Anti-Replay Security ---
uint64_t fnv1a64_scramble(uint64_t seq,                     // FNV-1a hash: scramble seq with masterID
                          const char* masterID);
int      decodeValidSequence(uint64_t scrambled,            // Decode + validate seq within window → 1=OK, 0=fail
                             const char* masterID,
                             uint64_t lastSeq,
                             uint64_t &decoded);
int      decodeRawSequence(uint64_t scrambled,              // Brute-force decode seq 0–1M (frame sanity check only)
                           const char* masterID,
                           uint64_t &decoded);

// --- Hardware Control ---
void     setupGPIO();                               // Configure button, LED, relay and debug LED pins
bool     readButton();                              // Read button pin → true = pressed (active LOW)
void     setLED(bool state);                        // Set status LED: true = ON, false = OFF (active LOW)
void     setRelay(bool state);                      // Set relay output: true = ON, false = OFF (active HIGH)
void     applyDimming(byte dimValue);               // Apply PWM dim level 0–100 % (placeholder for future PWM)

// --- WiFi & ESP-NOW Setup ---
void     setupWiFi();                               // Init WiFi in STA mode on fixed channel
void     setupESPNOW();                             // Init ESP-NOW stack, register broadcast peer and receive callback

// --- State Machine ---
void     changeState(SystemState newState);         // Transition to new state; increment version; clear flags

// --- Timer Management ---
void     createTimers();                            // Create main state timer and reset confirmation timer
void     startTimer(uint64_t timeout_us);           // Start one-shot main state timer (µs)
void     stopTimer();                               // Stop main state timer (safe if not running)
void     timerCallback(void* arg);                  // Main timer expiry callback → sets timerExpired flag
void     resetConfirmCallback(void* arg);           // Reset confirm timer expiry callback → sets resetConfirmExpired

// --- LED Visual Feedback ---
void     startLedBlinkTask(uint32_t intervalMs,     // Start background FreeRTOS LED blink task
                           uint32_t durationMs = 0);// durationMs = 0 → blink indefinitely
void     stopLedBlinkTask();                        // Stop LED blink task and turn LED off
void     ledBlinkTask(void* arg);                   // FreeRTOS task function — toggles LED at intervalMs

// --- Configuration Feedback ---
void     ackMasterConfig();                         // 3-step LED/relay visual confirmation of successful pairing
void     eraseData();                               // Factory reset: reinitialise all entries in RAM and NVS
void     handleConfigError(const char* reason);     // Log error, blink LED for 10 s, block until complete

// --- Debug ---
void     printMasterEntries();                      // Dump all master/unit entries to serial (DEBUG builds only)
const char* getMessageTypeName(uint8_t msgType);    // Allow translation of Message ID into text
// =====================================================================
//                     FUNCTION IMPLEMENTATIONS
// =====================================================================

// =====================================================================
// NVS / VERSION MANAGEMENT
// =====================================================================

// ~~~~~~~~~~ initializeEntries ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Resets all master entries to factory defaults in both RAM and NVS,
// then saves the current firmware version string.
//
// Called by checkVersion() on a firmware version mismatch, and by
// eraseData() on a user-confirmed factory reset.
//
// RAM initialisation:
//   - masterID set to "XXXXXXXXXXXX" — the unused-slot sentinel
//   - seq reset to 0
//   - group flag cleared
//   - all unit slots cleared to 0
//
// NVS state after call:
//   - All "master_N" keys overwritten with default masterEntry structs
//   - "version" key written by saveVersion()
//   - preferences.clear() is called first to remove any stale keys
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void initializeEntries() {
    DEBUG_PRINTLN(F("[INIT ENTRIES] Initialising Entries with default data..."));

    // Wipe entire NVS namespace before rewriting to remove any stale keys
    preferences.clear();

    // Reset every slot in the RAM array to defaults
    for (auto& entry : entries) {
        memcpy(entry.masterID, "XXXXXXXXXXXX", sizeof(entry.masterID));
        entry.seq   = 0;
        entry.group = false;
        memset(entry.combo.unit, 0, sizeof(entry.combo.unit));
    }

    // Persist default state and record current firmware version
    saveEntriesToPreferences();
    saveVersion();
}

// ~~~~~~~~~~ saveVersion ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Writes the current firmware version string to NVS under the key
// "version". Called by initializeEntries() after any reset, and by
// checkVersion() when a version mismatch is detected.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void saveVersion() {
    preferences.putString("version", version);
}

// ~~~~~~~~~~ checkVersion ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Compares the firmware version string compiled into this binary with
// the version string stored in NVS.
//
// Match   → continue normally; existing configuration is compatible.
// Mismatch → update NVS version, reinitialise all entries, and restart
//             so that the device boots cleanly with the new firmware.
//
// The 1-second delay before restart allows any pending serial output
// to flush in debug builds.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void checkVersion() {
    DEBUG_PRINTLN(F("[CHECK VERSION] Reading stored version from NVS..."));
    String storedVersion = preferences.getString("version", "");

    if (strcmp(version, storedVersion.c_str()) == 0) {
        DEBUG_PRINTLN(F(" - EEPROM Version match!"));
    } else {
        DEBUG_PRINTLN(F(" ❌ EEPROM version mismatch: updating..."));
        saveVersion();
        initializeEntries();
        vTaskDelay(pdMS_TO_TICKS(1000));  // Allow serial output to flush before restart
        esp_restart();
    }
}

// ~~~~~~~~~~ saveEntriesToPreferences ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Persists the entire entries[] RAM array to NVS. Each master record
// is stored as a raw binary blob under the key "master_N" where N is
// the array index (0 to maxEntries-1).
//
// Called after any change to entries[] (new registration, deletion,
// sequence update) to ensure configuration survives power loss.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void saveEntriesToPreferences() {
    DEBUG_PRINTLN(F("[SAVE ENTRIES] - Saving Master Entries to NVS"));
    for (int i = 0; i < maxEntries; i++) {
        String key = "master_" + String(i);
        size_t result = preferences.putBytes(key.c_str(), &entries[i], sizeof(masterEntry));
        //DEBUG_PRINTF(" - Saved entry %d, result: %d bytes\n", i, result);
#ifdef DEBUG
      // printMasterEntries();
#endif
    }
}

// ~~~~~~~~~~ loadEntriesFromPreferences ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Reads all master records from NVS into the entries[] RAM array.
// Called once during setup() after preferences.begin().
//
// Each record is read from the key "master_N" as a raw binary blob
// matching the masterEntry struct layout. If a key does not exist
// (first boot or after a clear), getBytes() returns 0 bytes and the
// RAM slot retains its compile-time default values.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void loadEntriesFromPreferences() {
    DEBUG_PRINTLN(F("️[LOAD ENTRIES]Loading Master Entries from NVS"));
    for (int i = 0; i < maxEntries; i++) {
        String key = "master_" + String(i);
        size_t result = preferences.getBytes(key.c_str(), &entries[i], sizeof(masterEntry));
       // DEBUG_PRINTF(" - Loaded entry %d, result: %d bytes\n", i, result);
    }
}

// ~~~~~~~~~~ eraseData ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Performs a factory reset by calling initializeEntries(), which clears
// all master/unit records from both RAM and NVS and resets the firmware
// version key.
//
// Called when the user confirms a factory reset by pressing the button
// while in RESET state.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void eraseData() {
    DEBUG_PRINTLN(F("[ERASE] Erase Requested"));
    initializeEntries();
//    DEBUG_PRINTLN(F(" - Data erased."));
}

// =====================================================================
// MASTER / UNIT MANAGEMENT
// =====================================================================

// ~~~~~~~~~~ findFreeMaster ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Scans entries[] for the first slot whose masterID equals the unused
// sentinel "XXXXXXXXXXXX".
//
// Returns: index (0 to maxEntries-1) of the free slot, or -1 if all
//          slots are occupied.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
int findFreeMaster() {
    DEBUG_PRINTLN(F("[FIND MASTER]️ Scanning for free Master entry"));
    for (int i = 0; i < maxEntries; i++) {
        if (strncmp(entries[i].masterID, "XXXXXXXXXXXX", sizeof(entries[i].masterID)) == 0) {
            DEBUG_PRINT(F(" - Free Master index found at: "));
            DEBUG_PRINTLN(i);
            return i;
        }
    }
    DEBUG_PRINTLN(F(" - No free Master entry found"));
    return -1;
}

// ~~~~~~~~~~ findFreeUnitInMaster ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Searches for the first unit slot with value 0 (unused sentinel)
// within the combo array of the specified master entry.
//
// Parameter: masterIx — index of the master entry to search
// Returns:   unit slot index (0 to maxUnits-1), or -1 if all slots
//            are occupied or masterIx is out of range.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
int findFreeUnitInMaster(int masterIx) {
    if (masterIx < 0 || masterIx >= maxEntries) return -1;
    DEBUG_PRINTLN(F("[FIND UNIT] Scanning for free Unit in Master entry"));

    for (int i = 0; i < maxUnits; i++) {
        if (entries[masterIx].combo.unit[i] == 0) {
            DEBUG_PRINT(F(" - Free Unit index found at: "));
            DEBUG_PRINTLN(i);
            return i;
        }
    }
    DEBUG_PRINTLN(F(" ⚠️ No free Unit found for this Master"));
    return -1;
}

// ~~~~~~~~~~ findMasterUnit ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Primary lookup function used by processReceivedMessage(). Searches
// entries[] for a matching masterID and, within that master, for the
// specified unit number. Sets three global variables as output:
//   masterIx  — index of the matched master (-1 if not found)
//   unitIx    — index of the matched unit   (-1 if not found)
//   slaveGroup — group flag from the matched master entry
//
// Group command handling (searchUnit == 0):
//   Unit slot value 0 is also the unused-slot sentinel, so a direct
//   search for unit 0 would spuriously match every empty slot.
//   To avoid this, searchUnit is set to 255 when the incoming unit
//   number is 0 (group command). No real unit number will ever be 255,
//   so the unit search correctly returns unitIx = -1 for group commands,
//   which is the expected result — group processing does not require a
//   specific unit to be found.
//
// Note: assigning -1 to the byte parameter produces 255 (unsigned
//       wrap-around), which is the actual value used in the comparison.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void findMasterUnit(const char* searchID, byte searchUnit) {
    // For group commands (unit == 0), use 255 as search target so we
    // never accidentally match an empty unit slot (also stored as 0)
    if (searchUnit == 0) searchUnit = -1;  // byte wrap: -1 → 255
    masterIx   = -1;
    unitIx     = -1;
    slaveGroup = false;
    DEBUG_PRINTLN(F("[FIND MASTER/UNIT] Scanning Entries for Master and Unit match"));

    for (int i = 0; i < maxEntries; i++) {
        if (strncmp(entries[i].masterID, searchID, sizeof(entries[i].masterID)) == 0) {
            masterIx   = i;
            slaveGroup = entries[i].group;
            for (int j = 0; j < maxUnits; j++) {
                if (entries[i].combo.unit[j] == searchUnit) {
                    unitIx = j;
                    break;
                }
            }
            break;  // Stop once master is found — IDs are unique
        }
    }

    if (masterIx != -1) {
        DEBUG_PRINT(F(" - Master ID index found: "));
        DEBUG_PRINTLN(masterIx);
        if (unitIx != -1) {
            DEBUG_PRINT(F(" - Unit index found: "));
            DEBUG_PRINTLN(unitIx);
            DEBUG_PRINT(F(" - Sequence: "));
            DEBUG_PRINTLN(entries[masterIx].seq);
            DEBUG_PRINT(F(" - Group state: "));
            DEBUG_PRINTLN(slaveGroup ? "true" : "false");
        } else {

            DEBUG_PRINTLN(F(" - Valid Unit not found in Master ID entry"));
        }
    } else {
        DEBUG_PRINTLN(F(" - Master ID not found"));
    }
}
// ~~~~~~~~~~ hasAnyAssociations ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Checks whether a master entry still has at least one active
// association — either a group flag or a registered unit.
//
// Parameters:
//   mIx (int) - Master index in entries[] array (0-based)
//
// Returns:
//   true  - Master has at least one association (group flag set OR
//           at least one non-zero unit slot)
//   false - Master has no associations (group = false AND all unit
//           slots == 0); safe to purge via deleteMaster()
//
// Called By:
//   - processMasterConfig() - after de-registration to decide whether
//     to purge the master entry or keep it with partial associations
//
// Notes:
//   - A unit slot value of 0 means empty/unassigned
//   - Checks group flag first (fast path before iterating unit slots)
//   - Does not modify any data (read-only)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
bool hasAnyAssociations(int mIx) {
    // Check if Group flag is active
    if (entries[mIx].group) return true;
    
    // Check all unit slots in the Combo struct
    for (int i = 0; i < maxUnits; i++) {
        if (entries[mIx].combo.unit[i] != 0) return true;
    }
    return false;
}

// ~~~~~~~~~~ findMasterIndex ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Lightweight master ID lookup — returns only the array index without
// setting any global variables. Used by processMasterConfig() where
// only the index is needed and unit information is not required.
//
// Returns: index (0 to maxEntries-1) if found, or -1 if not found.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
int findMasterIndex(const char* searchID) {
    for (int i = 0; i < maxEntries; i++) {
        if (strncmp(entries[i].masterID, searchID, 12) == 0) {
            return i;
        }
    }
    return -1;
}

// ~~~~~~~~~~ unitExistsInMaster ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Checks whether a specific unit number is already assigned to a master
// entry. Used by processMasterConfig() to prevent duplicate unit
// assignments.
//
// Parameters:
//   masterIx — index of the master entry to search
//   unit     — unit number to look for
//
// Returns: true if the unit number is present, false otherwise.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
bool unitExistsInMaster(int masterIx, uint8_t unit) {
    for (int i = 0; i < maxUnits; i++) {
        if (entries[masterIx].combo.unit[i] == unit) {
            return true;
        }
    }
    return false;
}

// ~~~~~~~~~~ deleteMaster ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Removes a master entry by resetting all its fields to defaults and
// immediately persisting the change to NVS.
//
// After this call the slot is available for a new registration
// (masterID == "XXXXXXXXXXXX" signals an unused slot).
//
// Parameter: index — entries[] index of the master to delete.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void deleteMaster(int index) {
    DEBUG_PRINT(F("[DELETE MASTER] Deleting Master Entry: "));
    DEBUG_PRINTLN(entries[index].masterID);

    memcpy(entries[index].masterID, "XXXXXXXXXXXX", sizeof(entries[index].masterID));
    entries[index].group = false;
    entries[index].seq   = 0;
    for (int i = 0; i < maxUnits; i++) {
        entries[index].combo.unit[i] = 0;
    }
    saveEntriesToPreferences();
}

// =====================================================================
// ERROR HANDLING AND VISUAL FEEDBACK
// =====================================================================

// ~~~~~~~~~~ handleConfigError ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Provides user feedback when a configuration operation fails.
// Logs the reason string to serial, then starts a rapid LED blink
// (ERROR_BLINK_INTERVAL_MS = 100 ms) for ERROR_BLINK_DURATION_MS
// (10 seconds), blocking the caller until the pattern completes.
//
// Blocking behaviour is intentional: it prevents the system from
// accepting further configuration commands during the error indication,
// giving the user clear unambiguous feedback.
//
// Parameter: reason — short description of the failure cause.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
/*void handleConfigError(const char* reason) {
    DEBUG_PRINT(F("[HANDLE ERROR] Configuration Error: "));
    DEBUG_PRINTLN(reason);
    stopLedBlinkTask();                                           // Clear any existing LED pattern
    startLedBlinkTask(ERROR_BLINK_INTERVAL_MS, ERROR_BLINK_DURATION_MS);
    while (ledTaskHandle != nullptr) {                            // Block until blink task self-terminates
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    DEBUG_PRINTLN(F(" - End of configuration error indication"));
}*/
void handleConfigError(const char* reason) {
    DEBUG_PRINT(F("[HANDLE ERROR] Configuration Error: "));
    DEBUG_PRINTLN(reason);

    // 1. Force a tiny pause to let the BROADCAST finish sending 
    // before we start heavy task manipulation.
    vTaskDelay(pdMS_TO_TICKS(50)); 

    stopLedBlinkTask();
    startLedBlinkTask(ERROR_BLINK_INTERVAL_MS, ERROR_BLINK_DURATION_MS);

    // 2. Instead of waiting 10 seconds, wait just enough (e.g., 500ms)
    // to ensure the LED task has started and the user sees the first few blinks.
    // This allows the broadcast to clear and the function to return.
    vTaskDelay(pdMS_TO_TICKS(500)); 

    DEBUG_PRINTLN(F(" - Error indication started, returning to system..."));
}

// ~~~~~~~~~~ printMasterEntries ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Dumps the complete entries[] array to serial output. Useful during
// development and troubleshooting to verify stored configurations.
//
// Output format per entry:
//   Entry N: ID=<masterID>, SEQ=<seq>, Group=<true|false>
//     Unit 0: <unit number>  (0 = unused slot)
//     ...
//     Unit (maxUnits-1): <unit number>
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void printMasterEntries() {
    DEBUG_PRINTLN(F(" - Printing all Master Entries"));
    for (int i = 0; i < maxEntries; i++) {
        DEBUG_PRINT(F("Entry "));  DEBUG_PRINT(i);
        DEBUG_PRINT(F(": ID="));   DEBUG_PRINT(entries[i].masterID);
        DEBUG_PRINT(F(": SEQ="));  DEBUG_PRINT(entries[i].seq);
        DEBUG_PRINT(F(", Group=")); DEBUG_PRINTLN(entries[i].group ? "true" : "false");
        for (int j = 0; j < maxUnits; j++) {
            DEBUG_PRINT(F("  Unit ")); DEBUG_PRINT(j);
            DEBUG_PRINT(F(": "));     DEBUG_PRINTLN(entries[i].combo.unit[j]);
        }
    }
}

// =====================================================================
// HARDWARE CONTROL
// =====================================================================

// ~~~~~~~~~~ applyDimming ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Placeholder for PWM dimming output. Currently logs the requested
// dim level and returns without driving any hardware.
//
// To implement:
//   - Configure a LEDC channel for the dimmer output pin in setupGPIO()
//   - Map dimValue (0–100) to the LEDC duty cycle range
//   - Consider applying gamma correction for perceptual linearity
//
// Parameter: dimValue — brightness level 0–100 %; values > 100 ignored.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void applyDimming(byte dimValue) {
    if (dimValue > 100) return;
    DEBUG_PRINTF("ℹ️ Applying DIM value %d\n", dimValue);
    // Add PWM / LEDC dimming implementation here
}

// ~~~~~~~~~~ setupGPIO ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Configures all GPIO pins using the ESP-IDF gpio_config() API:
//
//   BUTTON_PIN (GPIO0)  — input, internal pull-up, no interrupt
//   LED_PIN    (GPIO1)  — output, push-pull, no pull resistors
//   RELAY_PIN  (GPIO3)  — output, push-pull, no pull resistors
//   BLUE_LED_PIN (GPIO8) — output, debug builds only
//
// Initial output states:
//   LED   ON  (setLED(true)   — active LOW, pin driven LOW)
//   RELAY OFF (setRelay(false) — active HIGH, pin driven LOW)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setupGPIO() {
    // Button: input with internal pull-up (active LOW)
    gpio_config_t btn_config = {
        .pin_bit_mask  = (1ULL << BUTTON_PIN),
        .mode          = GPIO_MODE_INPUT,
        .pull_up_en    = GPIO_PULLUP_ENABLE,
        .pull_down_en  = GPIO_PULLDOWN_DISABLE,
        .intr_type     = GPIO_INTR_DISABLE
    };
    gpio_config(&btn_config);

#ifdef DEBUG
    // Debug blue LED: output (mirrors LED_PIN state)
    gpio_config_t blue_led_config = {
        .pin_bit_mask  = (1ULL << BLUE_LED_PIN),
        .mode          = GPIO_MODE_OUTPUT,
        .pull_up_en    = GPIO_PULLUP_DISABLE,
        .pull_down_en  = GPIO_PULLDOWN_DISABLE,
        .intr_type     = GPIO_INTR_DISABLE
    };
    gpio_config(&blue_led_config);
#endif

    // Status LED: output (active LOW)
    gpio_config_t led_config = {
        .pin_bit_mask  = (1ULL << LED_PIN),
        .mode          = GPIO_MODE_OUTPUT,
        .pull_up_en    = GPIO_PULLUP_DISABLE,
        .pull_down_en  = GPIO_PULLDOWN_DISABLE,
        .intr_type     = GPIO_INTR_DISABLE
    };
    gpio_config(&led_config);

    // Relay: output (active HIGH)
    gpio_config_t relay_config = {
        .pin_bit_mask  = (1ULL << RELAY_PIN),
        .mode          = GPIO_MODE_OUTPUT,
        .pull_up_en    = GPIO_PULLUP_DISABLE,
        .pull_down_en  = GPIO_PULLDOWN_DISABLE,
        .intr_type     = GPIO_INTR_DISABLE
    };
    gpio_config(&relay_config);

    // Safe initial output states
    setLED(true);    // LED ON — indicates device is powered and running
    setRelay(false); // Relay OFF — safe default, no load energised at startup
}

// ~~~~~~~~~~ readButton ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Returns the instantaneous state of the control button.
// The button is wired active LOW (press → pin = 0).
//
// Returns: true  = button pressed  (pin LOW)
//          false = button released (pin HIGH)
//
// Basic debouncing is provided by the 10 ms loop() delay. No additional
// debounce logic is implemented.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
bool readButton() {
    return gpio_get_level(BUTTON_PIN) == 0;  // Active LOW
}

// ~~~~~~~~~~ setLED ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Controls the status LED output. The LED is wired active LOW:
//   state = true  → pin driven LOW  → LED ON
//   state = false → pin driven HIGH → LED OFF
//
// In DEBUG builds, BLUE_LED_PIN mirrors the main LED state.
//
// For blinking patterns use startLedBlinkTask() rather than calling
// this function directly in a loop.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setLED(bool state) {
    gpio_set_level(LED_PIN, state ? 0 : 1);  // Active LOW
#ifdef DEBUG
    gpio_set_level(BLUE_LED_PIN, state ? 0 : 1);
#endif
}

// ~~~~~~~~~~ setRelay ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Controls the relay output. The relay is wired active HIGH:
//   state = true  → pin driven HIGH → relay energised (load ON)
//   state = false → pin driven LOW  → relay de-energised (load OFF)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setRelay(bool state) {
    gpio_set_level(RELAY_PIN, state ? 1 : 0);  // Active HIGH
    DEBUG_PRINTF ("[SET RELAY] Setting state to: %s\n",state ? "ON":"OFF");
}

// =====================================================================
// MESSAGE PROCESSING
// =====================================================================
// ~~~~~~~~~~ processReceivedMessage ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Main command handler for OPERATIONAL mode. Validates an incoming
// relay control command and drives the physical relay accordingly.
//
// Parameters:
//   masterID      (const char*) - Sender's master ID string
//   scrambled_seq (uint64_t)    - Anti-replay encoded sequence number
//   unitNumber    (byte)        - Target unit (0 = group command)
//   unitState     (bool)        - Requested relay state (ON/OFF)
//   groupState    (bool)        - True if this is a group broadcast
//   dimValue      (byte)        - Dimming level (ignored if not dimmable)
//
// Processing steps:
//   1. Locate master and unit — sets masterIx, unitIx, slaveGroup via
//      findMasterUnit(). Group commands arrive with unit == 0, which
//      causes findMasterUnit() to search for unit 255 (byte wrap),
//      correctly leaving unitIx = -1.
//
//   2. Reject unknown masters — if masterIx == -1 the sender is not
//      registered; message is discarded and function returns immediately.
//      Steps 3 and 4 are skipped entirely.
//
//   3. Anti-replay validation — only reached if masterIx != -1.
//      decodeValidSequence() checks that the scrambled sequence falls
//      within (lastSeq, lastSeq + window].
//      On failure: master entry is deleted (possible tampering or
//      desynchronisation) and the message is discarded.
//      On success: stored sequence updated and persisted to NVS via
//      saveEntriesToPreferences().
//
//   4. Relay control (three mutually exclusive paths):
//      a. GROUP mode  (slaveGroup && groupState): relay follows unitState
//         directly. A random jitter (0–150 ms) is applied before sending
//         status to avoid simultaneous ACK collisions among group slaves.
//         Status broadcast sent 3 times with 40 ms spacing.
//      b. UNIT mode   (unitIx != -1): relay follows unitState for the
//         specifically addressed unit. Optional dimming applied via
//         applyDimming() if isDimmable is set. If not dimmable, dimValue
//         is silently ignored.
//         Status broadcast sent 3 times with 40 ms spacing (no jitter).
//      c. UNASSIGNED  (unitIx == -1, not group): no relay change; the
//         command targets a different unit on the same master. Logged
//         and silently discarded.
//
// Status Broadcast:
//   - MSGSTA broadcast sent after every successful relay change
//   - Sent 3 times with 40 ms inter-message delay for reliability
//   - GROUP mode adds a random 0–150 ms pre-broadcast jitter
//   - Last iteration skips the trailing delay (i < 2 guard)
//
// Notes:
//   - setRelay() is called immediately (before status broadcast) for
//     fastest physical response
//   - deleteMaster() is called on sequence validation failure to protect
//     against replay attacks or desynchronisation
//   - Step 3 is inside the else branch of step 2 — it only executes
//
void processReceivedMessage(const char* masterID, uint64_t scrambled_seq, byte unitNumber, bool unitState, bool groupState, byte dimValue) {
    // Step 1: Locate master/unit — sets masterIx, unitIx, slaveGroup
    DEBUG_PRINTLN(F("[PROCESSING RECEIVE] message"));

    findMasterUnit(masterID, unitNumber);

    // Step 2: Reject unregistered masters
    if (masterIx == -1) {
        DEBUG_PRINTLN(F("[PROCESSING RECEIVE] ⚠️ Received unknown Master ID, ignoring."));
        return;
    }
    // Step 3: Anti-replay sequence validation
    else {
        if (!decodeValidSequence(scrambled_seq, masterID, entries[masterIx].seq, decodedSeq)) {
            DEBUG_PRINTF(" - Last Sequence: %llu\n", entries[masterIx].seq);
            DEBUG_PRINTF(" - Decoded Sequence: %llu\n", decodedRawSeq);
            deleteMaster(masterIx);  
            return;
        } else {
            DEBUG_PRINTF(" - Updating Master ID with sequence: %llu\n", decodedSeq);
            entries[masterIx].seq = decodedSeq;
            saveEntriesToPreferences();
        }
    }

    // Step 4a: GROUP MODE — relay follows unitState directly
    if (slaveGroup && groupState) {
        DEBUG_PRINTLN(F("[PROCESSING COMMAND] For Group"));
        setRelay(unitState); // Physical action first (Instant)

        // Micro-jitter to prevent collision with other slaves during group ACK
        uint32_t jitter = random(0, 150);
        DEBUG_PRINTF("[GROUP] Staggering status by %u ms\n", jitter);
        vTaskDelay(pdMS_TO_TICKS(jitter));

        // Send status 3 times
        for (int i = 0; i < sendBroadCntr; i++) {
            broadcastUpdateStatus(MSGSTA, masterID, unitNumber, unitState);
            if (i < 2) vTaskDelay(pdMS_TO_TICKS(sendBroadDelay)); 
        }
        return;
    }
    // Step 4b: UNIT MODE — relay control for the assigned unit only
    else if (unitIx != -1) {
        DEBUG_PRINTLN(F("[PROCESSING COMMAND] For Unit"));
        setRelay(unitState); // Physical action first (Instant)

        if (isDimmable) {
            applyDimming(dimValue);
        } else {
            DEBUG_PRINTLN(F(" - Unit is NOT Dimable, Dim value ignored"));
        }

        // Send status 3 times (No jitter needed for specific unit commands)
        for (int i = 0; i < sendBroadCntr; i++) {
            broadcastUpdateStatus(MSGSTA, masterID, unitNumber, unitState);
            if (i < 2) vTaskDelay(pdMS_TO_TICKS(sendBroadDelay)); 
        }
        return;
    }
    // Step 4c: UNASSIGNED — command is for a different unit; no action
    else {
        DEBUG_PRINTLN(F(" - Unit not found in Master entry"));
    }
}
// ~~~~~~~~~~ processMasterConfig ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Purpose:
//   Handle master/unit registration and deregistration requests received
//   while the slave is in CONFIGURATION mode.
//
// Returns:
//   true  — operation completed (caller may transition to OPERATIONAL)
//   false — operation failed or rejected (caller stays in CONFIGURATION)
//
// Behavior:
//   Protocol guard:
//     1. Reject immediately if groupState is true and unitNumber != 0 —
//        a group-mode registration must always target unit 0.
//        Returns false.
//
//   Case 1 — New master (not found in entries[]):
//     2. If unitState is false (deregister): call ackMasterConfig(),
//        send MSGDREG; no NVS write (cannot deregister an unknown master).
//        Returns true.
//     3. Find a free master slot; send MSGNOK and call handleConfigError()
//        if none available. Returns false.
//     4. Initialise new master entry with receivedID and seq
//     5. unitNumber != 0: register unit in slot[0], set group = false
//        unitNumber == 0: set group = true
//     6. Save to NVS, call ackMasterConfig(), send MSGREG.
//        Returns true.
//
//   Case 2 — Existing master (found in entries[]):
//     De-registration (unitState == false):
//     7.  unitNumber == 0: clear group flag if set
//         unitNumber != 0: search unit slots and zero the matching entry
//     8.  If any change occurred:
//           - No associations remain → call deleteMaster() to purge entry
//           - Associations remain    → save partial update to NVS
//     9.  No change (unit not found or flag already clear): log only
//     10. Always call ackMasterConfig(), send MSGDREG for synchronisation.
//         Returns true.
//
//     Registration (unitState == true):
//     11. unitNumber != 0:
//           - Unit already linked: mark alreadyExists (no NVS write)
//           - Unit not linked: find free unit slot; if found, add unit,
//             save to NVS; if no free slot, send MSGNOK, call
//             handleConfigError(). Returns false.
//     12. unitNumber == 0:
//           - Group flag already set: mark alreadyExists (no NVS write)
//           - Group flag not set: set flag, save to NVS
//     13. Always call ackMasterConfig(), send MSGREG for synchronisation.
//         Returns true.
//
// Use Case:
//   - Invoked by OnDataRecv() whenever a CONFIG-mode packet is received,
//     covering both initial pairing and association removal.
//   - Caller transitions to OPERATIONAL only when true is returned.
//
// Notes:
//   - unitState is dual-purpose: for unit commands it carries ON/OFF relay
//     state; for group operations (unitNumber == 0) it carries the desired
//     group flag value — intentional protocol design
//   - seq is stored only for new masters; existing master seq is managed
//     by the anti-replay mechanism in processReceivedMessage()
//   - deleteMaster() is called only when the last association is removed,
//     ensuring no orphaned master entries remain in NVS
//   - MSGDREG and MSGREG are always broadcast even when no NVS change
//     occurs, ensuring the master stays synchronised with slave state
//
// Parameters:
//   receivedID  — sender's master ID string (max 12 chars)
//   seq         — initial sequence number for new masters
//   groupState  — true if this is a group-mode registration
//   unitNumber  — target unit (0 = group / master-level operation)
//   unitState   — true = register (ON), false = deregister (OFF)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
bool processMasterConfig(const char* receivedID, uint64_t seq, bool groupState, uint8_t unitNumber, bool unitState) {
    DEBUG_PRINTLN(F("[PROCESS MASTER] Processing Master Configuration"));

    // Protocol Guard: Group commands must use Unit 0
    if (groupState == true && unitNumber != 0) {
        DEBUG_PRINTLN(F(" ❌ Error: Group state is true but unit number is not 0"));
        return false;
    }

    int mIx = findMasterIndex(receivedID);

    // ==========================================
    // CASE 1: NEW MASTER (Not in Slave memory)
    // ==========================================
    if (mIx == -1) {
        DEBUG_PRINTLN(F("[PROCESS MASTER] NO Master Entry Found"));

        // Case: Attempting to De-register a master we don't even know
        if (unitState == false) {
            DEBUG_PRINTLN(F("[NEW MASTER] Consolidation: Sending MSGDREG for unknown Master"));
            ackMasterConfig(); // Physical feedback for user
            broadcastUpdateStatus(MSGDREG, receivedID, unitNumber, unitState);
            return true;
        }

        // Case: Registration for New Master
        int freeMasterIx = findFreeMaster();
        if (freeMasterIx == -1) {
            DEBUG_PRINTLN(F(" ❌ No free master entries available"));
            broadcastUpdateStatus(MSGNOK, receivedID, unitNumber, unitState);
            handleConfigError("No space");
            return false;
        }
        
        // Initialize New Master Entry
        strncpy(entries[freeMasterIx].masterID, receivedID, 12);
        entries[freeMasterIx].masterID[12] = '\0';
        entries[freeMasterIx].seq = seq;

        if (unitNumber != 0) {
            // Register as specific Unit Master
            entries[freeMasterIx].combo.unit[0] = unitNumber;
            entries[freeMasterIx].group = false; 
            DEBUG_PRINTF("[NEW MASTER] Registered Unit %d\n", unitNumber);
        } else {
            // Register as Group Master (Unit 0)
            entries[freeMasterIx].group = true; 
            DEBUG_PRINTLN(F("[NEW MASTER] Registered as Group Master"));
        }

        saveEntriesToPreferences();
        ackMasterConfig();
        broadcastUpdateStatus(MSGREG, receivedID, unitNumber, unitState);
        return true;

    }
    
    // ==========================================
    // CASE 2: EXISTING MASTER (Already in memory)
    // ==========================================
    else {
        DEBUG_PRINTLN(F("[PROCESS MASTER] Master Entry EXISTS"));

        // --- SUB-CASE: DE-REGISTRATION (OFF Button) ---
        if (unitState == false) {
            bool changed = false;

            if (unitNumber == 0) {
                if (entries[mIx].group == true) {
                    DEBUG_PRINTLN(F("[DEREGISTRATION] Removing Group Flag..."));
                    entries[mIx].group = false;
                    changed = true;
                }
            } else {
                for (int i = 0; i < maxUnits; i++) {
                    if (entries[mIx].combo.unit[i] == unitNumber) {
                        DEBUG_PRINTF("[DEREGISTRATION] Removing Unit %d from slot %d\n", unitNumber, i);
                        entries[mIx].combo.unit[i] = 0;
                        changed = true;
                        break; 
                    }
                }
            }

            if (changed) {
                // Check if we should purge the Master entirely
                if (!hasAnyAssociations(mIx)) {
                    DEBUG_PRINTF("[DEREGISTRATION] No links left. Purging Master ID: %s\n", entries[mIx].masterID);
                    deleteMaster(mIx); 
                } else {
                    saveEntriesToPreferences();
                }
            } else {
                DEBUG_PRINTF("[DEREGISTRATION] Unit/Group %d already inactive. Consolidating.\n", unitNumber);
            }

            // ALWAYS confirm de-registration for synchronization
            ackMasterConfig();
            broadcastUpdateStatus(MSGDREG, receivedID, unitNumber, unitState);
            return true;

        } 
        
        // --- SUB-CASE: REGISTRATION (ON Button) ---
        else {
            bool alreadyExists = false;

            if (unitNumber != 0) {
                if (unitExistsInMaster(mIx, unitNumber)) {
                    alreadyExists = true;
                } else {
                    int freeUnitIx = findFreeUnitInMaster(mIx);
                    if (freeUnitIx != -1) {
                        entries[mIx].combo.unit[freeUnitIx] = unitNumber;
                        saveEntriesToPreferences();
                        DEBUG_PRINTF("[REGISTRATION] Unit %d added to Master\n", unitNumber);
                    } else {
                        broadcastUpdateStatus(MSGNOK, receivedID, unitNumber, unitState);
                        handleConfigError("❌ No free units for master");
                        return false;
                    }
                }
            } else {
                // Group Registration (Unit 0)
                if (entries[mIx].group == true) {
                    alreadyExists = true;
                } else {
                    entries[mIx].group = true;
                    saveEntriesToPreferences();
                    DEBUG_PRINTLN(F("[REGISTRATION] Group Flag enabled"));
                }
            }

            if (alreadyExists) {
                DEBUG_PRINTF("[REGISTRATION] Unit/Group %d already linked. Consolidating.\n", unitNumber);
            }

            // ALWAYS confirm registration for synchronization
            ackMasterConfig();
            broadcastUpdateStatus(MSGREG, receivedID, unitNumber, unitState);
            return true;
        }
    }
}
// =====================================================================
// ESP-NOW COMMUNICATION
// =====================================================================

// ~~~~~~~~~~ OnDataRecv ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// ESP-NOW receive callback — entry point for all incoming frames.
// Registered with esp_now_register_recv_cb() in setupESPNOW().
//
// Processing steps:
//   0. If frame length matches sizeof(updateMsg), copy into updateMsg
//      and log its fields (DEBUG builds only). This handles status
//      frames from slaves that may arrive on the same channel.
//   1. Validate frame length against sizeof(struct_message) — reject
//      and return if mismatch.
//   2. Run decodeRawSequence() as a basic sanity check — rejects
//      completely invalid or fabricated frames before any further
//      processing. This is NOT the anti-replay check; that happens
//      inside processReceivedMessage().
//   3. Log received fields to serial (DEBUG builds).
//   4. Route to state-specific handler:
//        OPERATIONAL   → processReceivedMessage()
//        CONFIGURATION → processMasterConfig(); if it returns true,
//                        stop config timers/LED, set LED ON, and
//                        transition to OPERATIONAL. If it returns
//                        false, remain in CONFIGURATION and let
//                        blink continue.
//        RESET         → message ignored (waiting for button)
//
// Note: the debug state print uses a three-way expression to correctly
// display all three possible states including RESET.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void OnDataRecv(const esp_now_recv_info_t *recv_info, const uint8_t *incomingData, int len) {
    DEBUG_PRINTLN(F("[RECEIVING DATA]️ Message"));
    // Step 0: For DEBUG only; display Master Battery Status message if received
#ifdef DEBUG             
        if (len == sizeof(updateMsg)) { 
          memcpy(&updateMsg, incomingData, sizeof(updateMsg));
          DEBUG_PRINT(F("[RECEIVING DATA DEBUG] Received UPDATE ESP-NOW update message from: "));
          DEBUG_PRINTLN (macStr);
          DEBUG_PRINTF (" - Message ID: %X → %s , Slave ID: %s, Master ID: %s, Unit: %d, State: %s\n",
                  updateMsg.msgId,
                  getMessageTypeName(updateMsg.msgId),
                  updateMsg.slaveID,
                  updateMsg.masterID,
                  updateMsg.unitNumber,
                  updateMsg.slaveState ? "ON" : "OFF");
              
        }
#endif          
    // Step 1: Check if Data received correspond to a Master Structured Message
    if (len == sizeof(struct_message)) {
        memcpy(&receivedData, incomingData, sizeof(receivedData));
        mac_addr = recv_info->src_addr;
        snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
                mac_addr[0], mac_addr[1], mac_addr[2],
                mac_addr[3], mac_addr[4], mac_addr[5]);
       // Step 2: Basic sequence sanity check (not anti-replay)
        if (!decodeRawSequence(receivedData.scrambled_seq, receivedData.masterID, decodedRawSeq)) {
            DEBUG_PRINTF(" ❌ Error: Invalid scramble sequence from %s\n", receivedData.masterID);
            return;
        }
        // Step 3: Debug logging
        DEBUG_PRINT(F("[RECEIVING DATA] Received valid DATA ESP-NOW message from "));
        for (int i = 0; i < 6; i++) {
            DEBUG_PRINTF("%02X", recv_info->src_addr[i]);
            if (i < 5) DEBUG_PRINT(":");
        }
        DEBUG_PRINTLN();
        DEBUG_PRINTF(" - Master ID: %s, Scramble Sequence: %llu, Raw Decoded Sequence: %llu, Unit: %d, State: %s, Group: %d, Dim: %d\n",
                    receivedData.masterID, receivedData.scrambled_seq, decodedRawSeq,
                    receivedData.unit, receivedData.unitState?"ON":"OFF", receivedData.group, receivedData.dimValue);
        DEBUG_PRINT(F("[RECEIVING DATA] Data received in state: "));
        // Three-way expression covers all states including RESET
        DEBUG_PRINTLN(systemState == OPERATIONAL ? "OPERATIONAL" :
                  systemState == CONFIGURATION ? "CONFIGURATION" : "RESET");
        // Step 4: Route to state handler
        switch (systemState) {
            case OPERATIONAL:
                processReceivedMessage(receivedData.masterID, receivedData.scrambled_seq,
                                   receivedData.unit, receivedData.unitState,
                                   receivedData.group, receivedData.dimValue);
                break;

            case CONFIGURATION:
                if (processMasterConfig(receivedData.masterID, decodedRawSeq,
                                 receivedData.group, receivedData.unit, receivedData.unitState)) {
                    stopTimer();
                    stopLedBlinkTask();
                    setLED(true);            
                    changeState(OPERATIONAL);
                }
                // If false is returned, we stay in CONFIGURATION and blinks continue.
                break;

            case RESET:
                DEBUG_PRINTLN(F("[RECEIVING DATA] Message ignored in RESET state"));
                break;
        }
    } 
     
    else {
        DEBUG_PRINTF(" ❌ Invalid Structured message size: %d (expected %d)\n",
                     len, sizeof(struct_message));
    }              
} 

// ~~~~~~~~~~ broadcastUpdateStatus ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Sends a status broadcast packet (espnow_update_message) to all
// ESP-NOW peers on the network. Used to acknowledge commands,
// confirm registrations, notify deletions, and report errors.
//
// Transmission:
//   The message is sent once via esp_now_send() to the broadcast
//   address. Callers that require redundancy are responsible for
//   calling this function multiple times with appropriate delays
//   (e.g. the 3-send loop with 40 ms spacing in processReceivedMessage).
//
// slaveID field:
//   Populated from WiFi.macAddress() formatted without colons.
//   Note: a local String named macStr is used here, which shadows the
//   global char macStr[18]. This is intentional — the local variable
//   has a different type and purpose (formatted for the packet field)
//   and does not affect the global debug string.
//
// Parameters:
//   msgId      — message type (MSGSTA / MSGREG / MSGDREG / MSGNOK / MSGBAT)
//   masterID   — target master identifier (12-char MAC string)
//   unitNumber — unit number associated with this status (0 = group)
//   slaveState — relay state or operation result to report
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void broadcastUpdateStatus(uint8_t msgId, const char* masterID, uint8_t unitNumber, bool slaveState) {
    updateMsg.msgId      = msgId;
    updateMsg.unitNumber = unitNumber;
    updateMsg.slaveState = slaveState;

    // Build slaveID from this device's own MAC address (no colons)
    String macStr = WiFi.macAddress();  // Local var — intentionally shadows global char macStr[]
    macStr.replace(":", "");
    strncpy(updateMsg.slaveID,  macStr.c_str(), sizeof(updateMsg.slaveID));
    strncpy(updateMsg.masterID, masterID,        sizeof(updateMsg.masterID));
    esp_now_send(broadcastAddress, (uint8_t*)&updateMsg, sizeof(updateMsg));
    DEBUG_PRINTLN (F("[BROADCAST UPDATE] Message"));
    DEBUG_PRINTF(" - Message ID: %X → %s , Slave ID: %s, Master ID; %s, Unit %d, State %s\n",
                 updateMsg.msgId,
                 getMessageTypeName(updateMsg.msgId),
                 updateMsg.slaveID, updateMsg.masterID,
                 updateMsg.unitNumber, updateMsg.slaveState ? "ON" : "OFF");
}

// =====================================================================
// ANTI-REPLAY SECURITY
// =====================================================================

// ~~~~~~~~~~ fnv1a64_scramble ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// FNV-1a 64-bit hash that scrambles a sequence number using the
// sender's masterID as a device-specific salt.
//
// Unlike the master-side implementation which pre-computes the MAC
// contribution into masterHashBasis, this slave-side version performs
// both steps on every call:
//   Step 1: Hash all 12 characters of masterID into the chain
//   Step 2: Hash all 8 bytes of the sequence number
//
// This mirrors the master's two-step process (initMacIDs + fnv1a64_scramble)
// in a single function, allowing the slave to reproduce the same output
// for any (masterID, seq) pair.
//
// Properties:
//   - Deterministic: same inputs always produce the same output
//   - Device-specific: different masterIDs produce different hashes
//   - NOT cryptographic: brute-force search is computationally feasible
//     (see decodeRawSequence); suitable for IoT anti-replay only
//
// Parameters:
//   seq      — sequence number to scramble
//   masterID — 12-character master device identifier (MAC-derived)
//
// Returns: 64-bit scrambled hash value
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
uint64_t fnv1a64_scramble(uint64_t seq, const char* masterID) {
    const uint64_t FNV_PRIME = 0x100000001b3;
    uint64_t hash = 0xcbf29ce484222325;  // FNV-1a 64-bit offset basis

    // Step 1: Mix in masterID (mirrors master's initMacIDs pre-seeding)
    for (int i = 0; i < 12; i++) {
        hash ^= (uint8_t)masterID[i];
        hash *= FNV_PRIME;
    }
    // Step 2: Mix in sequence number bytes (LSB first)
    for (int i = 0; i < 8; i++) {
        hash ^= (seq >> (8 * i)) & 0xFF;
        hash *= FNV_PRIME;
    }
    return hash;
}

// ~~~~~~~~~~ decodeValidSequence ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Validates and decodes a scrambled sequence number with windowed
// anti-replay protection. This is the security-critical decode path
// used by processReceivedMessage() for all operational commands.
//
// Algorithm:
//   Brute-force search over the range (lastSeq, lastSeq + window].
//   For each candidate, compute fnv1a64_scramble(candidate, masterID)
//   and compare with the received scrambled value. The first match is
//   the original sequence number.
//
// Security guarantees:
//   - Forward-only: only sequences strictly greater than lastSeq accepted
//   - Bounded window: sequences more than `window` steps ahead rejected
//   - Replay prevention: sequences ≤ lastSeq always rejected
//
// Parameters:
//   scrambled — received scrambled sequence value
//   masterID  — sender's 12-character master identifier
//   lastSeq   — last accepted sequence from this master (from entries[])
//   decoded   — output: decoded sequence number on success
//
// Returns: 1 = valid sequence found, 0 = rejected (replay / out of window
//          / wrong masterID / corrupted data)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
int decodeValidSequence(uint64_t scrambled, const char* masterID, uint64_t lastSeq, uint64_t &decoded) {
    DEBUG_PRINTLN (F("[VALIDATE SEQUENCE] Start validation"));
    for (uint64_t candidate = lastSeq + 1; candidate <= lastSeq + window; candidate++) {
        if (fnv1a64_scramble(candidate, masterID) == scrambled) {
            decoded = candidate;
            DEBUG_PRINTLN (F(" - Sequence is valid"));

            return 1;  // Valid sequence found
        }
    }
    DEBUG_PRINTLN (F(" - Sequence is invalid"));
    return 0;  // No match in window — reject
}

// ~~~~~~~~~~ decodeRawSequence ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Unrestricted brute-force decoder used as a basic frame sanity check
// in OnDataRecv(). Searches the range [0, 1,000,000] without any
// forward-only or window constraints.
//
// Purpose:
//   Filters out completely invalid or fabricated frames before they
//   reach processReceivedMessage(). It does NOT provide anti-replay
//   protection — that is handled exclusively by decodeValidSequence().
//
// Known limitation:
//   If a device has sent more than 1,000,000 messages (cumulative across
//   all power cycles, since sequence numbers are persisted to NVS),
//   this function will fail to find a match and reject all further
//   frames from that device. The search range may need to be increased
//   for long-running deployments.
//
// Performance:
//   Worst case: 1,000,000 FNV-1a hash iterations. On an ESP32-C3 at
//   80 MHz this completes in a few milliseconds — acceptable for a
//   receive callback, but worth monitoring if latency becomes an issue.
//
// Parameters:
//   scrambled — received scrambled sequence value
//   masterID  — sender's 12-character master identifier
//   decoded   — output: recovered sequence number on success
//
// Returns: 1 = sequence found, 0 = not found in [0, 1,000,000]
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
int decodeRawSequence(uint64_t scrambled, const char* masterID, uint64_t &decoded) {
    for (uint64_t candidate = 0; candidate <= 1000000ULL; candidate++) {
        if (fnv1a64_scramble(candidate, masterID) == scrambled) {
            decoded = candidate;
            return 1;
        }
    }
    return 0;
}

// =====================================================================
// WIFI & ESP-NOW SETUP
// =====================================================================

// ~~~~~~~~~~ setupWiFi ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Initialises the WiFi radio in Station (STA) mode and locks it to
// the shared ESP-NOW channel. No AP association is performed; the
// radio is used solely as an ESP-NOW transport.
//
// The loop waiting for WiFi.STA.started() is required on ESP32-C3
// because the radio needs a short initialisation period after
// WiFi.mode(WIFI_STA) before ESP-NOW can be initialised.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setupWiFi() {
    DEBUG_PRINTLN(F("[SETUP WIFI] Initializing Wi-Fi in Station mode..."));

    WiFi.mode(WIFI_STA);
    WiFi.setChannel(ESPNOW_WIFI_CHANNEL);

    // Wait for the WiFi radio to complete initialisation
    DEBUG_PRINT(F("[SETUP WIFI] ⏳ Waiting for Wi-Fi to start"));
    while (!WiFi.isConnected() && !WiFi.STA.started()) {
        DEBUG_PRINT(F("."));
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    DEBUG_PRINT(F("\n[SETUP WIFI] ✅ Wi-Fi STA mode started and channel set to: "));
    DEBUG_PRINTLN(ESPNOW_WIFI_CHANNEL);
    DEBUG_PRINTLN(F(" - Wi-Fi parameters: "));
    DEBUG_PRINTLN(F("   - Mode: STA"));
    DEBUG_PRINTLN("   - Slave MAC Address: " + WiFi.macAddress());
    DEBUG_PRINT(F("   - Slave is in Mode: "));
    switch (systemState) {
        case OPERATIONAL:    DEBUG_PRINTLN(F("OPERATIONAL"));   break;
        case CONFIGURATION:  DEBUG_PRINTLN(F("CONFIGURATION")); break;
        default:             DEBUG_PRINTLN(F("UNKNOWN"));       break;
    }
}

// ~~~~~~~~~~ setupESPNOW ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Initialises the ESP-NOW protocol stack, registers the broadcast
// peer, and registers OnDataRecv() as the receive callback.
//
// Broadcast peer registration is required so that esp_now_send() can
// transmit to FF:FF:FF:FF:FF:FF. Without it, send calls to the
// broadcast address will fail.
//
// On esp_now_init() failure the device restarts after 1 second rather
// than continuing in a broken state.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setupESPNOW() {
    DEBUG_PRINTLN(F("[SETUP ESPNOW] Initializing ESP-NOW..."));

    if (esp_now_init() != ESP_OK) {
        DEBUG_PRINTLN(F(" !!!! ESP-NOW init failed. Restarting..."));
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    DEBUG_PRINTLN(F("[SETUP ESPNOW] ESP-NOW initialized successfully"));

    // Register broadcast peer (required for esp_now_send to broadcast address)
    esp_now_peer_info_t peerInfo = {};
    peerInfo.channel = ESPNOW_WIFI_CHANNEL;
    peerInfo.encrypt = false;
    memcpy(peerInfo.peer_addr, broadcastAddress, 6);

    esp_err_t addResult = esp_now_add_peer(&peerInfo);
    if (addResult == ESP_OK) {
        DEBUG_PRINTLN(F("[SETUP ESPNOW] Slave Broadcast successfully added as a peer"));
    } else {
        DEBUG_PRINTLN(F(" ⚠️ Error adding Slave broadcast as a peer: "));
        DEBUG_PRINTLN(esp_err_to_name(addResult));
        return;
    }

    // Register receive callback — all incoming ESP-NOW frames routed here
    esp_now_register_recv_cb(OnDataRecv);
    DEBUG_PRINTLN(F("[SETUP ESPNOW] Receive callback registered"));
}

// =====================================================================
// STATE MACHINE
// =====================================================================

// ~~~~~~~~~~ changeState ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Central state transition function. All state changes must go through
// here to ensure consistent cleanup and version tracking.
//
// On every call:
//   - systemState is updated to newState
//   - stateVersion is incremented — any timer or button event that
//     captured an older version is automatically invalidated, preventing
//     stale events from affecting the new state
//   - externalConditionConfirmed is cleared
//   - externalConditionTimerHandle and resetConfirmTimerHandle are
//     stopped (safe no-op if not running)
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void changeState(SystemState newState) {
    systemState = newState;
    stateVersion++;
    externalConditionConfirmed = false;
    esp_timer_stop(externalConditionTimerHandle);
    esp_timer_stop(resetConfirmTimerHandle);
    DEBUG_PRINTF("[SYSTEM STATE]️ State changed → %s (version %u)\n", stateNames[newState], stateVersion);
}

// =====================================================================
// TIMER MANAGEMENT
// =====================================================================

// ~~~~~~~~~~ createTimers ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Creates two one-shot ESP32 hardware timers at startup:
//
//   timerHandle — main state timer used for:
//     - Long press detection (OPERATIONAL: fires after WATCHDOG_DURATION_S)
//     - Configuration mode timeout (CONFIGURATION: auto-return if no pairing)
//
//   resetConfirmTimerHandle — reset confirmation window timer:
//     - Started when entering RESET mode
//     - Fires after WATCHDOG_DURATION_S if user does not confirm
//
// Both timers use ESP_TIMER_TASK dispatch (callbacks run in the timer
// task, not in an ISR) and communicate with loop() via volatile flags.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void createTimers() {
    DEBUG_PRINTLN(F("[TIMERS] Create State Timer"));
    esp_timer_create_args_t timerArgs = {
        .callback        = &timerCallback,
        .arg             = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name            = "state_timer"
    };
    esp_timer_create(&timerArgs, &timerHandle);

    DEBUG_PRINTLN(F("[TIMERS]️ Create Reset Confirm Timer"));
    esp_timer_create_args_t resetArgs = {
        .callback        = &resetConfirmCallback,
        .arg             = nullptr,
        .dispatch_method = ESP_TIMER_TASK,
        .name            = "reset_confirm"
    };
    esp_timer_create(&resetArgs, &resetConfirmTimerHandle);
}

// ~~~~~~~~~~ timerCallback ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Hardware timer callback for the main state timer. Runs in the
// ESP_TIMER_TASK context — must be fast and non-blocking.
//
// Sets timerExpired = true; the flag is polled and cleared by loop()
// which then executes the appropriate state transition logic.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void timerCallback(void* arg) {
    timerExpired = true;
}

// ~~~~~~~~~~ resetConfirmCallback ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Hardware timer callback for the reset confirmation window timer.
// Runs in the ESP_TIMER_TASK context — must be fast and non-blocking.
//
// Sets resetConfirmExpired = true; the flag is polled and cleared by
// loop() which returns the system to OPERATIONAL if the user did not
// confirm the reset within the window.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void resetConfirmCallback(void* arg) {
    resetConfirmExpired = true;
}

// ~~~~~~~~~~ startTimer ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Starts the main one-shot state timer with the given timeout.
// If the timer is already running it will be restarted (the previous
// timeout is cancelled and replaced).
//
// Parameter: timeout_us — timeout duration in microseconds.
//            Typical value: WATCHDOG_DURATION_S * 1000000ULL
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void startTimer(uint64_t timeout_us) {
    esp_timer_start_once(timerHandle, timeout_us);
}

// ~~~~~~~~~~ stopTimer ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Stops the main state timer. Safe to call even if the timer is not
// currently running (esp_timer_stop returns ESP_ERR_INVALID_STATE
// which is silently ignored here).
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void stopTimer() {
    esp_timer_stop(timerHandle);
}

// =====================================================================
// LED VISUAL FEEDBACK
// =====================================================================

// ~~~~~~~~~~ startLedBlinkTask ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Creates a FreeRTOS background task that toggles the LED at the
// specified interval. If a blink task is already running, this call
// is ignored (prevents duplicate tasks).
//
// Parameters passed to the task via heap-allocated BlinkParams:
//   intervalMs — LED toggle period in milliseconds
//   durationMs — total blink duration (0 = run indefinitely)
//
// The task self-terminates and sets ledTaskHandle = nullptr when
// durationMs expires, allowing handleConfigError() to detect completion
// by polling ledTaskHandle.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void startLedBlinkTask(uint32_t intervalMs, uint32_t durationMs) {
    if (ledTaskHandle == nullptr) {
        BlinkParams* params = (BlinkParams*)malloc(sizeof(BlinkParams));
        params->intervalMs = intervalMs;
        params->durationMs = durationMs;
        xTaskCreate(
            ledBlinkTask,
            "LED_Blink_Task",
            1024,
            (void*)params,
            1,
            &ledTaskHandle
        );
    }
}

// ~~~~~~~~~~ stopLedBlinkTask ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Terminates the LED blink task if running and turns the LED off.
// Safe to call when no blink task is active.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void stopLedBlinkTask() {
    if (ledTaskHandle != nullptr) {
        vTaskDelete(ledTaskHandle);
        ledTaskHandle = nullptr;
    }
    setLED(false);  // Ensure LED is off after task is stopped
}

// ~~~~~~~~~~ ledBlinkTask ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// FreeRTOS task function that toggles the LED at intervalMs and
// self-terminates after durationMs (or runs indefinitely if durationMs
// is 0).
//
// BlinkParams is freed at the start of the task (not by the caller)
// to avoid a memory leak if the task is deleted externally before the
// parameters are used.
//
// Self-termination sequence:
//   1. Turn LED off
//   2. Set ledTaskHandle = nullptr (signals caller the task is done)
//   3. Call vTaskDelete(NULL) to delete this task
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void ledBlinkTask(void* arg) {
    BlinkParams* params   = (BlinkParams*)arg;
    uint32_t     interval = params->intervalMs;
    uint32_t     duration = params->durationMs;
    free(params);  // Free immediately — data is now in local variables

    bool          ledState  = false;
    unsigned long startTime = millis();

    while (true) {
        ledState = !ledState;
        setLED(ledState);
        vTaskDelay(pdMS_TO_TICKS(interval));

        if (duration > 0 && (millis() - startTime >= duration)) {
            setLED(false);           // Ensure LED off before exit
            ledTaskHandle = nullptr; // Signal to caller that task is done
            vTaskDelete(NULL);       // Self-terminate
        }
    }
}

// =====================================================================
// CONFIGURATION FEEDBACK
// =====================================================================

// ~~~~~~~~~~ ackMasterConfig ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Provides a distinct 3-second visual confirmation sequence after a
// successful master/unit pairing or deletion. Uses both LED and relay
// so the user can identify which physical device was just configured.
//
// Sequence (each step = MASTER_ACK_TIMING):
//   1. LED OFF, Relay ON
//   2. LED ON,  Relay OFF
//   3. LED OFF, Relay ON
//   4. LED ON,  Relay OFF  ← final state (relay de-energised)
//
// Any active timers and LED blink tasks are stopped before the sequence
// begins to prevent interference.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void ackMasterConfig() {
    DEBUG_PRINTLN(F("[LED ACK] Visual Master Configuration acknowledge"));
    stopTimer();
    stopLedBlinkTask();
    setLED(false);   setRelay(true);  vTaskDelay(pdMS_TO_TICKS(MASTER_ACK_TIMING));
    setLED(true);    setRelay(false); vTaskDelay(pdMS_TO_TICKS(MASTER_ACK_TIMING));
    setLED(false);   setRelay(true);  vTaskDelay(pdMS_TO_TICKS(MASTER_ACK_TIMING));
    setLED(true);    setRelay(false); // Final state: LED ON, Relay OFF
}
// =====================================================================
// DEBUG HELPER
// =====================================================================
// ~~~~~~~~~~ getMessageTypeName ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Purpose:
//    Translates hex message identifiers into readable text for debugging.
// Behavior:
//    Returns a string literal based on the MSG type; returns "UNKNOWN" if no match.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
const char* getMessageTypeName(uint8_t msgType) {
    switch (msgType) {
        case MSGSTA:  return "STATUS_REPLY";
        case MSGREG:  return "MASTER_REG";
        case MSGDREG: return "MASTER_DEREG";
        case MSGNOK:  return "NO_SPACE_ERR";
        case MSGBAT:  return "BATTERY_LOW";
        default:      return "UNKNOWN_MSG";
    }
}
// =====================================================================
// SYSTEM SETUP
// =====================================================================

// ~~~~~~~~~~ setup ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// One-time system initialisation. Runs once on power-on or restart.
//
// Initialisation sequence (dependency-driven):
//   1. Serial — opened first so all subsequent steps can log (DEBUG only)
//   2. GPIO — pins must be configured before any setLED/setRelay calls
//   3. Preferences — NVS namespace opened before checkVersion() reads it
//   4. Version check — must run before loadEntriesFromPreferences() to
//      ensure the stored data format is compatible with this firmware
//   5. Timer creation — timers must exist before loop() tries to use them
//   6. Load entries — restore master configurations from NVS into RAM
//   7. WiFi — radio must be up before ESP-NOW can be initialised
//   8. ESP-NOW — registered last; receive callback active from this point
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void setup() {
#ifdef DEBUG
    Serial.begin(115200);
    vTaskDelay(pdMS_TO_TICKS(2000));  // Wait for serial monitor to connect
#endif

    DEBUG_PRINTLN(F("\n[SETUP] Starting ESP32-C3 Slave - Broadcast Receiver"));

    setupGPIO();

    preferences.begin(preferencesNamespace, false);
    checkVersion();

    DEBUG_PRINTF(" - Firmware Version: %s\n", version);
    DEBUG_PRINTF(" - Sequence Window: %u\n", window);
    DEBUG_PRINT(" - Unit is: ");
    DEBUG_PRINTLN(isDimmable ? "Dimmable" : "NOT Dimmable");

    createTimers();
    loadEntriesFromPreferences();
    setupWiFi();
    setupESPNOW();

    DEBUG_PRINTLN(F("[SETUP] Setup Completed"));

#ifdef DEBUG
    printMasterEntries();
#endif
}

// =====================================================================
// MAIN LOOP
// =====================================================================

// ~~~~~~~~~~ loop ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
// Main state machine — runs continuously after setup(). Handles button
// events, timer expirations, and state transitions.
//
// Sections:
//   1. Button press detection (rising edge: released → pressed)
//      - OPERATIONAL:   start watchdog timer for long-press detection
//      - CONFIGURATION: immediate return to OPERATIONAL
//      - RESET:         confirm factory reset, erase data, broadcast
//
//   2. Button release detection (falling edge: pressed → released)
//      - OPERATIONAL + short press (< 10 s): enter CONFIGURATION mode,
//        start LED blink and watchdog timer
//      - Long press (≥ 10 s): handled by timer expiration (section 3)
//
//   3. Main timer expiration (timerExpired flag)
//      - OPERATIONAL + button still held: enter RESET mode, start
//        reset confirmation timer and rapid LED blink
//      - CONFIGURATION + timeout: auto-return to OPERATIONAL
//      - Stale version (state changed since timer started): ignored
//
//   4. Reset confirmation timer expiration (resetConfirmExpired flag)
//      - RESET + timeout without button press: return to OPERATIONAL
//
//   5. Loop delay — 10 ms via vTaskDelay() for basic debouncing and
//      to yield CPU to other FreeRTOS tasks
//
// State version checking (buttonPressVersion, timerStartVersion,
// resetConfirmVersion) ensures that events queued before a state
// change are discarded and do not affect the new state.
// ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void loop() {
    bool          btnState = readButton();
    unsigned long now      = millis();

    // ----- 1. Button Press (rising edge) -----
    if (btnState && !buttonPressed) {
        buttonPressed     = true;
        buttonPressStart  = now;
        buttonPressVersion = stateVersion;
        DEBUG_PRINTLN(F("[BUTTON DETECTION] Button pressed"));

        if (systemState == OPERATIONAL) {
            timerStartVersion = stateVersion;
            startTimer(WATCHDOG_DURATION_S * 1000000ULL);  // Detect long press
        }
        else if (systemState == CONFIGURATION) {
            DEBUG_PRINTLN(F(" - Button in CONFIGURATION → back to OPERATIONAL"));
            stopTimer();
            stopLedBlinkTask();
            setLED(true);
            changeState(OPERATIONAL);
        }
        else if (systemState == RESET) {
            DEBUG_PRINTLN(F("[BUTTON DETECTION] Erase confirmed in RESET"));
            ackMasterConfig();
            broadcastUpdateStatus(MSGDREG, "AAAAAAAAAAAA", 0, 0);  // Notify all masters
            esp_timer_stop(resetConfirmTimerHandle);
            eraseData();
            setLED(true);
            changeState(OPERATIONAL);
        }
    }

    // ----- 2. Button Release (falling edge) -----
    if (!btnState && buttonPressed) {
        buttonPressed = false;
        unsigned long pressedDuration = now - buttonPressStart;
        DEBUG_PRINTF("[BUTTON DETECTION] Button released after %lu ms\n", pressedDuration);

        if (buttonPressVersion == stateVersion) {
            if (systemState == OPERATIONAL) {
                stopTimer();
                if (pressedDuration < 10000) {  // Short press → CONFIGURATION
                    DEBUG_PRINTLN(F("[BUTTON DETECTION] Short press → CONFIGURATION"));
                    changeState(CONFIGURATION);
                    stopLedBlinkTask();
                    startLedBlinkTask(BLINK_INTERVAL_MS);  // Slow blink = config mode
                    timerStartVersion = stateVersion;
                    startTimer(WATCHDOG_DURATION_S * 1000000ULL);  // Auto-return timeout
                }
                // Long press (≥ 10 s) is handled by timerExpired in section 3
            }
        }
    }

    // ----- 3. Main Timer Expiration -----
    if (timerExpired) {
        timerExpired = false;
        if (timerStartVersion == stateVersion) {
            if (systemState == OPERATIONAL && buttonPressed) {
                // Long press confirmed → enter RESET mode
                DEBUG_PRINTLN(F("[BUTTON DETECTION] Long press → RESET"));
                changeState(RESET);
                stopLedBlinkTask();
                startLedBlinkTask(RESET_BLINK_INTERVAL_MS);  // Fast blink = reset mode
                resetConfirmVersion = stateVersion;
                esp_timer_start_once(resetConfirmTimerHandle, WATCHDOG_DURATION_S * 1000000ULL);
            }
            else if (systemState == CONFIGURATION) {
                // Config timeout — no pairing received
                DEBUG_PRINTLN(F(" - CONFIGURATION → timeout no data → OPERATIONAL"));
                stopLedBlinkTask();
                setLED(true);
                changeState(OPERATIONAL);
            }
        } else {
            DEBUG_PRINTLN(F("[BUTTON DETECTION] Timer expired → version mismatch"));
        }
    }

    // ----- 4. Reset Confirmation Timer Expiration -----
    if (resetConfirmExpired) {
        resetConfirmExpired = false;
        if (resetConfirmVersion == stateVersion && systemState == RESET) {
            // User did not confirm reset within the window
            DEBUG_PRINTLN(F("[BUTTON DETECTION] RESET timeout → no confirm → OPERATIONAL"));
            stopLedBlinkTask();
            setLED(true);
            changeState(OPERATIONAL);
        }
    }

    // ----- 5. Loop delay -----
    vTaskDelay(pdMS_TO_TICKS(10));  // Yield CPU + basic button debounce
}
