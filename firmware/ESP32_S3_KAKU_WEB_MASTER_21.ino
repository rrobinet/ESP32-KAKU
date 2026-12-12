
//==============================================================================
//                            LIBRARY INCLUDES
//==============================================================================
#include <WiFi.h>          // WiFi connectivity - handles STA and AP modes
#include <WebServer.h>     // HTTP web server for configuration interface
#include <WiFiClient.h>    // WiFi client for MQTT connections
#include <ESPmDNS.h>       // mDNS responder for local network discovery (e.g., house_scheduler.local)
#include <esp_wifi.h>      // Low-level WiFi control - channel management for ESP-NOW
#include <esp_now.h>       // ESP-NOW protocol - wireless communication with remote units
#include <esp_mac.h>       // MAC address utilities - retrieve and set device MAC addresses for WiFi/BT/Ethernet
#include <esp_sntp.h>      // Required for sntp_get_sync_status
#include <Preferences.h>   // NVS (Non-Volatile Storage) wrapper for persistent configuration
#include <CSS.h>           // Custom CSS styles for web interface
#include <time.h>          // Time functions for NTP synchronization and timezone handling
#include "driver/gpio.h"   // GPIO driver for hardware pin control (LED, button)
#include <Wire.h>          // I2C communication for DS3231 RTC module
#include <PubSubClient.h>  // MQTT client library for IoT messaging
#include <nvs_flash.h>     // Flash memory management for NVS operations
#include <RTClib.h>        // DS3231 Real-Time Clock library for accurate timekeeping     
//==============================================================================
//                            EXTERNAL
//==============================================================================
extern const char REVISION_INFO[]; // Used to display Revison History HTML Page
//==============================================================================
//                            DEBUG MACROS
//==============================================================================
#define DEBUG  // Comment out this line to disable all debug output
#ifdef DEBUG
  #define DEBUG_PRINT(x)     Serial.print(x)     // Print without newline
  #define DEBUG_PRINTLN(x)   Serial.println(x)   // Print with newline
  #define DEBUG_PRINTF(...)  Serial.printf(__VA_ARGS__)  // Formatted print
#else
  #define DEBUG_PRINT(x)     // No-op when DEBUG disabled
  #define DEBUG_PRINTLN(x)   // No-op when DEBUG disabled
  #define DEBUG_PRINTF(...)  // No-op when DEBUG disabled
#endif
//==============================================================================
//                         FIRMWARE VERSION
//==============================================================================
#define CURRENT_VERSION "2.1"  // Current firmware version string
//==============================================================================
//                         GLOBAL OBJECTS
//==============================================================================
WebServer server(80);               // HTTP server on port 80 for web interface
Preferences prefs;                  // NVS storage handler for persistent data
WiFiClient espClient;               // WiFi client for MQTT broker connection
PubSubClient mqttClient(espClient); // MQTT client for IoT messaging
RTC_DS3231 rtc;                     // Real-time clock object for DS3231 module                     
//==============================================================================
//                         ESP-NOW CONSTANTS
//==============================================================================
uint8_t broadcastAddress[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};  // Broadcast MAC for ESP-NOW (all devices)
uint64_t seqNum = 0;                // Message sequence number for ESP-NOW packets
int messagesSinceSave = 0;          // Counter for messages since last NVS save
const int saveInterval = 20;        // Save sequence number to NVS every 20 messages
const int sequenceOffset = 25;      // Offset added to sequence number on startup 
//==============================================================================
//                         SYSTEM LIMITS
//==============================================================================
const int maxUnits = 17;            // Maximum number of slave units (switches/devices) including Group 0
const int maxMasters= 5;            // Maximum number of master controllers (remotes)
const int eventsPerDay=4;           // Maximum scheduled events per unit per day
int ackFailMax = 5;                 // Maximum consecutive ACK failures before marking unit offline              
//==============================================================================
//                         RTC TEMPERATURE VARIABLE
//==============================================================================
float rtcTemperature = NAN;         // NAN means “no valid reading yet”
//==============================================================================
//                         MAC & IP ADDRESS VARIABLES
//==============================================================================
uint8_t mac[6];                     // This device's MAC address (binary format)
String ipString;                    // Store the ESP 32 IP address as a string  
uint64_t masterHashBasis;           // The "pre-baked" part of sequence security scramble                  
//==============================================================================
//                         PAIRING & REGISTRATION
//==============================================================================
int activePairingIdx = -1;          // Index of unit currently being paired (-1 = none)
int sendBroadOperCntr = 3;           // Number of broadcast messages to send avoiding messages lost in operation
int sendBroadRegCntr = 1;           // Number of broadcast messages to send avoiding messages lost in registarion
int sendBroadCntr = sendBroadOperCntr;// Number of broadcast messages to send avoiding messages lost 
const int sendBroadDelay = 500;     // Delay in ms between broadcasts
String capturedSlaveMac = "";       // MAC address captured during pairing process
bool masterRegistryFull = false;    // Flag indicating master registry is at capacity 
const unsigned long registrationWatchdog = 7000;   // Average time for a slave to fulfill a registarion (User + LED + relay)
int pendingUnitIdx = -1;           // Avoid to deregister all Units with the same SlaveID
//==============================================================================
//                         STATUS FLAGS
//==============================================================================
bool globalInternetStatus = false;  // True if internet connectivity is available
bool staFailedFlag = false;         // True if WiFi STA connection failed
bool channelMismatchFlag = false;   // True if WiFi channel doesn't match ESP-NOW channel
bool mqttConnectedFlag = false;     // True if connected to MQTT broker
bool isSchedulerRunning = false;    // True if scheduler task is active
bool isEspNowActive = false;        // True if ESP-NOW is running
bool isEspNowOK = false;            // True if ESP-NOW is initialized
bool isRTCavailable = false;        // True if DS3231 RTC module detected
bool ntpDue = true;                 // True if NTP sync is needed
bool isClockSynced = false;         // True if Clock is synchronised
bool isRTCpresent   = false;        // True is RTC hardware present
volatile bool mqttFlash = false;    // True during MQTT LED flash (volatile for ISR)    
//==============================================================================
//                         TIME & TIMEZONE
//==============================================================================
String lastSyncTime = "None";       // Timestamp of last successful NTP/RTC sync
constexpr uint8_t UI_TO_WDAY[7] = {1, 2, 3, 4, 5, 6, 0};  // Map UI day index to tm_wday (Mon=1...Sun=0)
//==============================================================================
//                         WEB SESSION MANAGEMENT
//==============================================================================
IPAddress currentManagerIP = IPAddress(0,0,0,0);  // IP of currently logged-in manager
unsigned long lastActivityTime = 0;               // Timestamp of last web activity
const unsigned long SESSION_TIMEOUT = 300000;     // Session timeout in ms (5 minutes) 
//==============================================================================
//                         STATE MACHINE ENUMS
//==============================================================================
enum ResetState { RESET_IDLE, RESET_WAIT_SECOND_PRESS};  // Reset button state machine
ResetState resetState = RESET_IDLE;  // Current reset button state
TickType_t ackStart = 0;             // Timestamp when ACK wait started

enum RegResult { REG_IDLE, REG_WAITING, REG_SUCCESS_FB, REG_SUCCESS_FC, REG_SUCCESS_FA, REG_FAILURE_FD};  // Registration result states
volatile RegResult currentRegResult = REG_IDLE;  // Current registration status (volatile for task access)
//==============================================================================
//                         MQTT VARIABLES
//==============================================================================
String mqttGlobalPayload = "";      // Buffer for MQTT message payload      
//==============================================================================
//                         HARDWARE PIN DEFINITIONS
//==============================================================================
#define STATUS_LED   GPIO_NUM_2   // Status LED pin (built-in LED)
#define RESET_BTN    GPIO_NUM_1   // Reset button input pin
#define SDA_PIN      GPIO_NUM_8   // I2C data pin for RTC
#define SCL_PIN      GPIO_NUM_9   // I2C clock pin for RTC
#define DS3231_ADDRESS 0x68       // I2C address of DS3231 RTC module       
//==============================================================================
//                         ESPNOW CONSTANT
//==============================================================================
#define ESPNOW_WIFI_CHANNEL 6                  // WiFi channel for ESP-NOW communication
//==============================================================================
//                         TIMING CONSTANTS
//==============================================================================
#define SCHEDULER_TICK 20000                   // Scheduler check interval in ms (20 seconds)
#define BLINK_PERIOD_SCHEDULE       0          // LED ON during normal scheduling (0 = solid)
#define BLINK_PERIOD_REGISTRATION   1000       // LED blink period during pairing (500ms)
#define BLINK_PERIOD_RESET_ACK      200        // LED blink period during reset confirmation (200ms)
#define MQTT_FLASH_TIME_MS          100        // Duration of MQTT activity LED flash (100ms)
#define RESET_HOLD_TIME_MS          10000      // Hold time for reset button (10 seconds)
#define RESET_CONFIRM_WINDOW_MS     2000       // Time window for reset confirmation (2 seconds)  
//==============================================================================
//                         STRING LENGTH LIMITS
//==============================================================================
#define MAX_WEB_NAME_LEN        32       // Max length for web interface name
#define MAX_SSID_LEN            32       // Max WiFi SSID length (IEEE 802.11 standard)
#define MAX_SSID_PASS_LEN       63       // Max WiFi password length (WPA2 standard)
#define MAX_UNIT_NAME_LEN       16       // Max length for slave unit names
#define MAX_WEB_USER_LEN         8       // Max length for web login username
#define MAX_WEB_PASS_LEN         8       // Max length for web login password
#define MAX_MQTT_TOPIC_LEN      16       // Max length for MQTT topic string
#define MAX_MQTT_USER_LEN       8        // Max length for MQTT username
#define MAX_MQTT_PASS_LEN       8        // Max length for MQTT password
#define MAX_MQTT_DNS_LEN        253      // Max DNS hostname length (RFC 1035)
#define MAX_MQTT_IP_LEN         15       // Max IPv4 address length (xxx.xxx.xxx.xxx)  
//==============================================================================
//                         DEFAULT CONFIGURATION VALUES
//==============================================================================
#define DEFAULT_TZREGION   "CET"              // Default timezone (Central European Time)
#define DEFAULT_MDNSNAME   "web_controller"   // Default mDNS hostname
#define DEFAULT_WEBUSER    "admin"            // Default web interface username
#define DEFAULT_WEBPASS    "admin"            // Default web interface password
#define DEFAULT_APSSID     "web_controller"   // Default Access Point SSID
#define DEFAULT_APPASS     "ESP_now2"         // Default Access Point password
#define DEFAULT_MQTTTOPIC  ""                 // Default MQTT topic prefix
#define DEFAULT_MQTTUSER   ""                 // Default MQTT username
#define DEFAULT_MQTTPASS   ""                 // Default MQTT password
#define DEFAULT_MQTTDNS    ""                 // Default MQTT broker DNS name
#define DEFAULT_MQTTIP     ""                 // Default MQTT broker IP address
#define DEFAULT_WIFIMODE   "AP"               // Default WiFi mode (AP or STA)
#define DEFAULT_STASSID    ""                 // Default station mode SSID (empty = none)
#define DEFAULT_STAPASS    ""                 // Default station mode password (empty = none)
//==============================================================================
//                         ESP-NOW MESSAGE STRUCTURES
//==============================================================================
typedef struct __attribute__((packed)) {
    char masterID[13];      // MAC address of the master controller sending the message
    uint64_t scrambledSeq;  // Scrambled sequence number for security/validation
    byte unit;              // Target unit number (1-16)
    bool buttonState;       // Desired state: true=ON, false=OFF
    bool group;             // Group command flag (affects multiple units)
    byte dimValue;          // Dimming level (0-255) for dimmable units
} struct_message;
struct_message masterData;  // Global instance for incoming master commands

typedef struct __attribute__((packed)) {
  uint8_t updateMsgId;      // Message type identifier (MSGSTA, MSGREG, etc.)
  char slaveMac[13];        // MAC address of the slave unit
  char masterMac[13];       // MAC address of the master controller
  uint8_t unitNumber;       // Unit number being updated
  bool slaveState;          // Current state of the slave unit
} espnow_update_message;
espnow_update_message updateMsg;  // Global instance for status updates
//==============================================================================
//                         ESP-NOW MESSAGE IDs
//==============================================================================
#define MSGTMP  0xF9           // Temperature update message
#define MSGSTA  0xFA           // Status update message
#define MSGREG  0xFB           // Registration request message
#define MSGDREG 0xFC           // De-registration message
#define MSGNOK  0xFD           // Negative acknowledgment (error/failure)
#define MSGBAT  0xFE           // Battery status message           
//==============================================================================
//                         CONFIGURATION STRUCTURE
//==============================================================================
struct Config {
  String tzRegion;      // Timezone region (e.g., "CET", "PST")
  String mdnsName;      // mDNS hostname for network discovery
  String wifiMode;      // WiFi operation mode: "AP" or "STA"
  String webUser;       // Web interface login username
  String webPass;       // Web interface login password
  String apSSID;        // Access Point SSID when in AP mode
  String apPass;        // Access Point password when in AP mode
  String staSSID;       // Station mode WiFi SSID (router connection)
  String staPass;       // Station mode WiFi password
  String mqttTopic;     // MQTT topic prefix for publishing/subscribing
  String mqttUser;      // MQTT broker username
  String mqttPass;      // MQTT broker password
  String mqttDNS;       // MQTT broker DNS hostname
  String mqttIP;        // MQTT broker IP address
  float rtcTempOffset;  // RTC temperature offset
};
Config config;          // Global configuration instance
//==============================================================================
//                         UNIT REGISTRY STRUCTURE
//==============================================================================
struct UnitRecord {
  int number;        // Unit number (1-16)
  String name;       // User-assigned name for the unit
  String mac;        // MAC address of the slave device
  String state;      // Current state: "ON", "OFF", "DEAD", or "?"
  int ack;           // Acknowledgment failure counter
};
UnitRecord units[maxUnits];  // Array of all registered units

constexpr const char* STATE_ON   = "ON";    // Unit is powered on
constexpr const char* STATE_OFF  = "OFF";   // Unit is powered off
constexpr const char* STATE_DEAD = "DEAD";  // Unit is offline/not responding
constexpr const char* STATE_UNK  = "?";     // Unit state is unknown

//==============================================================================
//                         GROUP REGISTRY STRUCTURE
//==============================================================================
const int maxGroupMembers = 16;             // Maximum SlaveIds recorded as group membership
struct GroupMember {
    String mac;
    String name;
};
GroupMember groupMembers[maxGroupMembers];
//==============================================================================
//                         MASTER REGISTRY STRUCTURE
//==============================================================================
struct MasterRecord {
  int number;        // Master controller number (1-5)
  String name;       // User-assigned name for the remote masters
  String mac;        // MAC address of the master controller
  String state;      // Current state/status of the master
};
MasterRecord masters[maxMasters];  // Array of all registered master controllers
//==============================================================================
//                         SCHEDULE STRUCTURE
//==============================================================================
struct Event {
  int16_t minutes;   // Time of day in minutes from midnight (0-1439, -1 = inactive)
  bool turnOn;       // Action to perform: true = turn ON, false = turn OFF
  bool enabled;    // NEW: true = active, false = paused/skipped   
};
Event scheduleRAM[maxUnits][7][eventsPerDay];  // 3D array: [unit][day_of_week][event_slot]

//==============================================================================
//                         MQTT PAYLOAD STRUCTURE
//==============================================================================
struct MQTTPayload {
  char from[32];      // Source identifier (device name/MAC)
  char msgId[8];      // Message type identifier
  int unitId;         // Target unit ID number
  char unitName[32];  // Name of the unit being controlled
  char unitState[8];  // Desired state ("ON", "OFF", etc.)
};
////////////////////////////////////////////////////////////////////////////////
//                         FUNCTION DECLARATIONS - WEB INTERFACE
//==============================================================================
//                         FUNCTION DECLARATIONS - HEADER and FOOTER
//==============================================================================
String buildHeader(const String &titleText);
String buildFooter();
String htmlEscape(const String& input);
//==============================================================================
//                         FUNCTION DECLARATIONS - SYSTEM
//==============================================================================
String buildSystemPage();
void handleSystem();
//==============================================================================
//                         FUNCTION DECLARATIONS - CONFIGUATION
//==============================================================================
String buildConfigPage(String statusMessage, String statusType);
void handleConfig();
void handleSaveConfig();
//==============================================================================
//                         FUNCTION DECLARATIONS - REGISTRATION
//==============================================================================
String buildRegisterPage(String msg, String cssClass);
void handleRegisterPage();
void handleUpdateReg();
//==============================================================================
//                         FUNCTION DECLARATIONS - SCHEDULER
//==============================================================================
String buildSchedulerPage(int unit, const String& statusMessage);
String buildWeeklyForm(int unit);
void handleScheduler();
void handleSaveSchedule();
//==============================================================================
//                         FUNCTION DECLARATIONS - UNITS
//==============================================================================
String buildUnitsPage(const String& statusMessage = "");
String buildUnitsForm();
void handleUnits();
void handleUnitsJSON();
//==============================================================================
//                         FUNCTION DECLARATIONS - MASTERS
//==============================================================================
String buildMastersPage(const String& statusMessage);
void handleMastersManager();
void handleSaveMasters();
void handleMastersJSON();
//==============================================================================
//                         FUNCTION DECLARATIONS - MANAGE
//==============================================================================
void handleManage();
void handleControl();
//==============================================================================
//                         FUNCTION DECLARATIONS - SYSTEM ACTIONS
//==============================================================================
void handleRestart();
void handleLogout();
void handleNotFound();
//==============================================================================
//                         FUNCTION DECLARATIONS - AUTHENTICATION
//==============================================================================
bool isAuthenticated(); 
void handleDenied (); 
void handleForceLogin();
//==============================================================================
//                         FUNCTION DECLARATIONS - GROUP
//==============================================================================
void handleViewGroup();
//==============================================================================
//                         FUNCTION DECLARATIONS - REVISION
//==============================================================================
void handleRevision();
////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
//                     FUNCTION DECLARATIONS - SYSTEM
//==============================================================================
//                         FUNCTION DECLARATIONS - NVS STORAGE
//==============================================================================
void validateVersion();            //***1 Check firmware version and handle upgrades
void formatNVSUnconditionally();   //***2 Erase all NVS data (factory reset storage)
void initNVS();                    //***3 Initialize NVS namespace and partitions
void loadNVS();                    //***4 Load configuration from NVS to RAM
void factoryRST();                 //***5 Reset all settings to factory defaults
void initSeqNum();                 //***6 Initialize ESP-NOW sequence number
void loadSeqNum();                 //***7 Load sequence number from NVS
void saveSeqNum();                 //***8 Save sequence number to NVS
//==============================================================================
//                         FUNCTION DECLARATIONS - SECURITY
//==============================================================================
uint64_t fnv1a64_scramble(uint64_t seq);  //***9 Generate scrambled sequence number for ESP-NOW security
//==============================================================================
//                         FUNCTION DECLARATIONS - GPIO & TASKS
//==============================================================================
static void init_gpio(void);       //***10 Initialize GPIO pins (LED, button)
void ledTask(void *pvParameter);   //***11 FreeRTOS task for LED status indication
void ledSOS();                     //***12 Flash LED in SOS pattern (emergency signal)
void buttonTask(void *pvParameter);//***13 FreeRTOS task for button press handling
//==============================================================================
//                         FUNCTION DECLARATIONS - WIFI
//==============================================================================
void setupWiFi();                  //***14 Configure and start WiFi (AP or STA mode)
void wifiWatchdogTask(void *pvParameter); //***15 Monitor WiFi connection and reconnect if needed
bool isValidFQDN(const String& dns); //***17 Validate fully qualified domain name format
bool isValidIP(String str);        //***18 Validate IPv4 address format
//==============================================================================
//                         FUNCTION DECLARATIONS - ESP-NOW
//==============================================================================
void setupESPNOW();                //***19 Initialize ESP-NOW protocol
void onEspNowRecv(const esp_now_recv_info* info, const uint8_t* data, int len); //***20 ESP-NOW receive callback
void broadcastSlave(byte unit, bool state,bool isGroup = false ); //***21 Send ON/OFF command to slave unit
void setUnitMac(int unitId, const String& mac); //***22 Save slave MAC address to NVS
void setMasterMac(int masterId, const String& mac); //***23 Save master MAC address to NVS
void handleStatusAcknowledge(const espnow_update_message &updateMsg, String rxSlaveMac); //***24 Process status ACK from slave
void handleRegistrationSuccess(const espnow_update_message &updateMsg, String rxSlaveMac); //***25 Process successful registration
void handleDeregistrationSuccess(const espnow_update_message &updateMsg, String rxSlaveMac, String target); //***26 Process deregistration
void handleRegistrationFailure(const espnow_update_message &updateMsg, String rxSlaveMac); //***27 Process failed registration
void handleBatteryLow(const espnow_update_message &updateMsg, String targetMaster); //***28 Process battery warning from remote
void updateEspNowInterface();      //***55 Register or re-register the ESP-NOW broadcast peer on the correct WiFi
//==============================================================================
//                         FUNCTION DECLARATIONS - MQTT
//==============================================================================
void setupMQTT();                  //***29 Configure MQTT client settings
void mqttTask(void *pvParameters); //***30 FreeRTOS task for MQTT connection management
bool reconnectMQTT();              //***31 Attempt to reconnect to MQTT broker
void createMQTTPayload(uint8_t msgId, int unitId, const String& state, const String& customName = "");//***32 Build MQTT message payload
void publishMQTTState();           //***33 Publish unit state to MQTT broker
//==============================================================================
//                         FUNCTION DECLARATIONS - MASTER MANAGEMENT
//==============================================================================
void setMasterName(int masterId, const String& name); //***34 Update remote Master controller name
void resetAllMasters();            //***35 Clear all master controller registrations
void updateMasterStatus(String mac, String newState); //***36 Update master controller status
//==============================================================================
//                         FUNCTION DECLARATIONS - SCHEDULER
//==============================================================================
void schedulerTask(void *pvParameters); //***37 FreeRTOS task for schedule execution
void checkAllSchedules();          //***38 Check and trigger scheduled events
void parseStringToRAM(int u, int d, String raw); //***39 Parse schedule string into RAM array
//==============================================================================
//                         FUNCTION DECLARATIONS - TIME & RTC
//==============================================================================
void applyTimezone();              //***40 Apply timezone configuration to system
void syncNtpToRtc();               //***41 Sync RTC from NTP server
void setupRTC();                   //***42 Initialize DS3231 RTC module
void syncEspFromRtc();             //***43 Sync ESP32 time from RTC
//==============================================================================
//                         FUNCTION DECLARATIONS - DIAGNOSTICS
//==============================================================================
void dumpFullSystemState();        //***44 Print complete system status to serial
void dumpRTCtoSerial();            //***45 Print RTC registers and status to serial
//==============================================================================
//                         FUNCTION DECLARATIONS - RTC SENSOR
//==============================================================================
float getRTCTemperature();         //***46 Read temperature from RTC sensor
void rtcTemperatureTask(void *parameter);//***16 Get temperature and check RTC status
//==============================================================================
//                         FUNCTION DECLARATIONS - UTILITIES
//==============================================================================
String macToString(const uint8_t* mac); //***47 Convert MAC address bytes to string
void replacePlaceholder(String &html, const String &placeholder, const String &value); //***48 Replace HTML template placeholders
String buildTimezoneOptions();     //***49 Generate timezone dropdown options HTML
String buildUnitRows();            //***50 Generate unit configuration table rows HTML
boolean isSystemHealthy();         //***51 Check overall system health status
void lockEspNowChannel();          //***52 Forces WiFi to operate on the ESP-NOW dedicated channel
boolean isEspNowAvailable();       //***53 Check for ESP Now availability
void initMacIDs();                 //***54 Read the device MAC address and pre-compute the FNV-1a hash basis
const char* getMessageTypeName(uint8_t msgType); //***56 Translate message status into readable string
String getSystemUptime();          //***57 Format the system time for uptime display
//==============================================================================


////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
//
//                      FUNCTION IMPLEMENTATIONS
//
//==============================================================================
//+++1==========================================================================
// validateVersion
//==============================================================================
// Purpose:
//   Verify firmware version matches stored version in NVS. If versions differ,
//   perform factory reset to ensure clean configuration for new firmware.
//
// Behavior:
//   1. Read stored version from NVS "system" namespace
//   2. Compare with CURRENT_VERSION constant
//   3. If mismatch detected:
//      - Call factoryRST() to clear all NVS data
//      - Write new version to fresh "system" namespace in NVS
//      - Restart ESP32 to apply clean configuration
//   4. If match: Continue normal operation
//
// Use Case:
//   - Prevents configuration corruption after firmware updates
//   - Ensures compatibility between firmware and stored settings
//   - Automatically migrates to new firmware structure
// Side Effects:
//   - Clears all user configuration if version mismatch detected
//
// Notes:
//   - Version string defined in CURRENT_VERSION macro
//   - Irreversible operation - all user configuration data is permanently lost
//     on version mismatch; no backup is performed
//==============================================================================
void validateVersion() {
  prefs.begin("system", true);
  String storedVersion = prefs.getString("version", "");
  prefs.end();
  if (storedVersion != CURRENT_VERSION) {
    DEBUG_PRINTF("[VALIDATE VERSION] Mismatch (%s vs %s). Resetting...\n", 
                 storedVersion.c_str(), CURRENT_VERSION);
    factoryRST();
    prefs.begin("system", false);  
    prefs.putString("version", CURRENT_VERSION);
    prefs.end();
    DEBUG_PRINTLN(F("[VALIDATE VERSION] Reset complete. Restarting..."));
    vTaskDelay(pdMS_TO_TICKS(1000));
    ESP.restart();   
  } else {
    DEBUG_PRINTF("[VALIDATE VERSION] %s validated.\n", CURRENT_VERSION);
  }
}
//---1==========================================================================
//+++2==========================================================================
// formatNVSUnconditionally
//==============================================================================
// Purpose:
//   Completely erase all data from NVS (Non-Volatile Storage) flash partition
//   and reinitialize it to factory-fresh state. This is a destructive operation
//   that cannot be undone.
//
// Behavior:
//   1. Call nvs_flash_erase() to wipe entire NVS partition
//   2. Check erase operation result and log status
//   3. Call nvs_flash_init() to reinitialize empty partition
//   4. System now has blank storage with no configuration data
//
// Use Case:
//   - Factory reset operations
//   - Firmware version migration (called indirectly via factoryRST)
//   - Recovery from corrupted NVS data
//   - Development/debugging to start with clean slate
//
// Data Loss:
//   ALL stored data is permanently deleted, including:
//   - WiFi credentials (STA SSID/password)
//   - MQTT broker settings
//   - Unit and master controller registrations
//   - Unit names and MAC addresses
//   - Schedules for all units
//   - Web interface credentials
//   - Timezone settings
//   - Sequence numbers
//
// Called By:
//   - factoryRST() - direct caller for both user-initiated resets
//                    and firmware version mismatch handling
//
// Warning:
//   This function does NOT restart the system. Caller must handle restart
//   if needed. Configuration must be reloaded or system will use defaults.
//
// Notes:
//   - "Unconditionally" means no confirmation prompt or safety checks
//   - Low-level operation using esp_err_t return codes
//   - Does not preserve any data - use with extreme caution
//==============================================================================
void formatNVSUnconditionally() {
    DEBUG_PRINTLN(F("[FORMAT NVS] !!! TOTAL WIPE STARTING !!!"));
    esp_err_t err = nvs_flash_erase();
    if (err == ESP_OK) {
        DEBUG_PRINTLN(F("[FORMAT NVS] Partition erased successfully."));
    } else {
        DEBUG_PRINTF("[FORMAT NVS] Erase failed! Error: %s\n", esp_err_to_name(err));
    }
    nvs_flash_init();
    DEBUG_PRINTLN(F("[FORMAT NVS] Flash re-initialized. Storage is now empty."));
}
//---2==========================================================================
//+++3==========================================================================
// initNVS
//==============================================================================
// Purpose:
//   Initialize all NVS namespaces with factory default values. This function
//   sets up a clean, working configuration across all storage namespaces
//   (config, units, group_reg, masters, schedule).
//
// Behavior:
//   1. Config Namespace:
//      - Clear all existing config data
//      - Write default system settings (timezone, mDNS, WiFi mode)
//      - Write default credentials (web login, AP/STA passwords)
//      - Write default MQTT broker settings
//      - Write default RTC temperature offset (0.0)
//
//   2. Units Namespace:
//      - Clear all unit registrations
//      - Create placeholders for all units (0-based indexing)
//      - Index 0: reserved as "Group" slot (name = "Group")
//      - Index 1+: set default names "Unit 1", "Unit 2", etc.
//      - Set all MAC addresses to "Unknown"
//
//   3. Group Registry Namespace (group_reg):  ← NEW
//      - Write current groupMembers[] RAM array to NVS
//      - Keys: "gMac0".."gMacN" and "gName0".."gNameN"
//      - No clear() — overwrites existing keys with current RAM values
//
//   4. Masters Namespace:
//      - Clear all master controller registrations
//      - Create placeholders for all 5 masters (1-based indexing)
//      - Set default names: "Controller 1", "Controller 2", etc.
//      - Set all MAC addresses to "Unknown"
//
//   5. Schedule Namespace:
//      - Clear all stored schedules from NVS
//      - Wipe schedule RAM array:
//          * minutes = -1    (inactive)
//          * turnOn  = false
//          * enabled = true  (event enabled by default)
//
// Default Values Applied:
//   System:     DEFAULT_TZREGION, DEFAULT_MDNSNAME, DEFAULT_WIFIMODE
//   Web Auth:   DEFAULT_WEBUSER, DEFAULT_WEBPASS
//   AP Mode:    DEFAULT_APSSID, DEFAULT_APPASS
//   STA Mode:   DEFAULT_STASSID (empty), DEFAULT_STAPASS (empty)
//   MQTT:       DEFAULT_MQTTTOPIC, DEFAULT_MQTTUSER, DEFAULT_MQTTPASS,
//               DEFAULT_MQTTDNS, DEFAULT_MQTTIP
//   RTC:        rtcTempOffset = 0.0
//   Schedule:   minutes = -1, turnOn = false, enabled = true
//
// Use Case:
//   - First-time system initialization
//   - Factory reset operations
//   - Recovery from corrupted configuration
//   - Development/testing with known baseline state
//
// Called By:
//   - factoryRST() - during factory reset process
//
// Post-Conditions:
//   - All NVS namespaces populated with valid default data
//   - System ready for normal operation (but needs restart to apply)
//   - No units or masters registered (all "Unknown")
//   - No schedules active (minutes = -1), all events enabled by default
//   - Group registry reflects current groupMembers[] RAM state
//
// Notes:
//   - Units namespace uses 0-based indexing; index 0 is the Group slot
//   - Masters namespace uses 1-based indexing (1 to maxMasters)
//   - group_reg namespace is NOT cleared before writing — it overwrites
//     existing keys with values from groupMembers[] RAM array
//   - Does NOT automatically restart system
//   - Caller should call loadNVS() afterward to sync RAM with NVS
//   - All defaults defined as #define constants at top of main file
//   - scheduleRAM[u][d][e].enabled = true means event slot is active
//     and will be evaluated by the scheduler once minutes is set
//==============================================================================
void initNVS() {
    DEBUG_PRINTLN(F("[INIT NVS] Factory Resetting all structures..."));
    prefs.begin("config", false);         
    prefs.clear();                        
    prefs.putString("tzRegion", DEFAULT_TZREGION);    
    prefs.putString("mdnsName", DEFAULT_MDNSNAME);    
    prefs.putString("wifiMode", DEFAULT_WIFIMODE);    
    prefs.putString("staSSID",  DEFAULT_STASSID);     
    prefs.putString("staPass",  DEFAULT_STAPASS);     
    prefs.putString("webUser",  DEFAULT_WEBUSER);     
    prefs.putString("webPass",  DEFAULT_WEBPASS);     
    prefs.putString("apSSID",   DEFAULT_APSSID);      
    prefs.putString("apPass",   DEFAULT_APPASS);      
    prefs.putString("mqttTopic", DEFAULT_MQTTTOPIC);  
    prefs.putString("mqttUser", DEFAULT_MQTTUSER);    
    prefs.putString("mqttPass", DEFAULT_MQTTPASS);    
    prefs.putString("mqttDNS",  DEFAULT_MQTTDNS);     
    prefs.putString("mqttIP",   DEFAULT_MQTTIP); 
    prefs.putFloat("rtcTempOffset", 0.0);     
    prefs.end();                          
    DEBUG_PRINTLN(F("[INIT NVS] Config namespace initialized."));
    // --- Units Registry (Handling Unit 0 to 17) ---
    prefs.begin("units", false);          
    prefs.clear();                        
    for (int i = 0; i < maxUnits; i++) { // Changed to <= to include unit 16
        String nameKey = "uName" + String(i);
        String macKey  = "uMac" + String(i);
        if (i == 0) {
            prefs.putString(nameKey.c_str(), "Group"); 
        } else {
           prefs.putString(nameKey.c_str(), "Unit " + String(i));
        }
        prefs.putString(macKey.c_str(),  "Unknown");
    }
    prefs.end();
    DEBUG_PRINTLN(F("[INIT NVS] Unit namespace initialized."));
    prefs.begin("group_reg", false);
    for (int i = 0; i < maxGroupMembers; i++) {
        // Constructing keys like "gMac0", "gName0", "gMac1", etc.
        String macKey = "gMac" + String(i);
        String nameKey = "gName" + String(i);     
        prefs.putString(macKey.c_str(), groupMembers[i].mac);
        prefs.putString(nameKey.c_str(), groupMembers[i].name);
    }
    prefs.end();
    DEBUG_PRINTLN("[INIT NVS] Group membership initialized.");
    prefs.begin("masters", false);        
    prefs.clear();                        
    for (int i = 0; i < maxMasters; i++) {
        int id = i + 1;
        String nameKey = "mName" + String(id);
        String macKey  = "mMac" + String(id);
        prefs.putString(nameKey.c_str(), "Controller " + String(id));
        prefs.putString(macKey.c_str(),  "Unknown");
    }
    prefs.end();                          
    DEBUG_PRINTLN(F("[INIT NVS] Masters registry initialized (1-based keys)."));
    prefs.begin("schedule", false);       
    prefs.clear();                        
    prefs.end();                          
    for (int u = 0; u < maxUnits; u++) {           
        for (int d = 0; d < 7; d++) {              
            for (int e = 0; e < eventsPerDay; e++) { 
                scheduleRAM[u][d][e].minutes = -1;
                scheduleRAM[u][d][e].turnOn = false;
                scheduleRAM[u][d][e].enabled = true;
            }
        }
    }
    DEBUG_PRINTLN(F("[INIT NVS] Schedules wiped (NVS and RAM)."));  
}
//---3==========================================================================
//+++4==========================================================================
// loadNVS
//==============================================================================
// Purpose:
//   Load all configuration data from NVS (Non-Volatile Storage) into RAM
//   structures. This syncs the persistent storage with active runtime variables
//   so the system operates with saved settings.
//
// Behavior:
//   1. Config Namespace:
//      - Load system settings into config struct
//      - Load WiFi credentials (AP and STA mode)
//      - Load web interface authentication
//      - Load MQTT broker settings
//      - Load RTC temperature offset
//      - Falls back to DEFAULT_* constants if key missing
//
//   2. Units Namespace:
//      - Load all unit records into units[] array (0-based, 0 to maxUnits-1)
//      - Index 0: reserved Group slot, default name = "Group"
//      - Index 1+: unit records, default name = "Unit N"
//      - Restore unit names and MAC addresses (default MAC = "Unknown")
//      - Initialize runtime state to "?" and ack to 0
//      - Keys are 0-based: uName0, uMac0, uName1, uMac1, etc.
//      - units[i].number set to i (no offset)
//
//   3. Masters Namespace:
//      - Load all master controller records into masters[] array
//      - Restore master names and MAC addresses
//      - Uses 0-based keys (mName0, mMac0, etc.)
//      - masters[i].number set to i (no offset)
//      - Default name = "Controller N", default MAC = "Unknown"
//      - Initialize runtime state to "?"
//
//   4. Group Registry Namespace (group_reg):
//      - Load all group member records into groupMembers[] array
//      - Restore MAC addresses (default = "") and names (default = "N.A.")
//      - Keys: "gMac0".."gMacN" and "gName0".."gNameN"
//
//   5. Schedule Namespace:
//      - Load all schedules for all units and days
//      - Key format: "u0_d0" through "u{maxUnits-1}_d6" (0-based)
//      - Calls parseStringToRAM(u, d, raw) for each unit/day combination
//
// Data Loaded:
//   Config:     tzRegion, mdnsName, wifiMode, staSSID/Pass, webUser/Pass,
//               apSSID/Pass, mqttTopic/User/Pass/DNS/IP, rtcTempOffset
//   Units:      number, name, mac (state and ack initialized at runtime)
//   Masters:    name, mac (state initialized at runtime)
//   Group Reg:  mac, name for each group member slot
//   Schedules:  Full weekly schedule for all units via parseStringToRAM()
//
// Use Case:
//   - System startup (called from setup())
//   - After factory reset with initNVS()
//   - After manual NVS modification (development/recovery)
//
// Called By:
//   - setup() - during system initialization
//   - After initNVS() to load newly written defaults
//
// Indexing Details:
//   - Units:    0-based keys and array (uName0 → units[0], no offset)
//   - Masters:  0-based keys and array (mName0 → masters[0], no offset)
//   - Schedule: 0-based keys: "u0_d0" (unit 0, day 0 = Sunday)
//   - Group:    0-based keys: "gMac0" → groupMembers[0]
//
// Post-Conditions:
//   - config struct populated with system settings
//   - units[] array contains all unit data (index 0 = Group slot)
//   - masters[] array contains all master controller data
//   - groupMembers[] array contains all group member data
//   - scheduleRAM[][][] contains all parsed schedules
//   - System ready to operate with loaded configuration
//
// Notes:
//   - All namespaces opened in read-only mode (true)
//   - Falls back to defaults if keys don't exist (safe initialization)
//   - Runtime fields (state, ack) reset to initial values regardless of NVS
//   - Does not validate data — assumes NVS contains valid values
//   - All namespaces use 0-based NVS keys
//==============================================================================
void loadNVS() {
  DEBUG_PRINTLN(F("[LOAD NVS] Start Loading data into RAM..."));
  
  // 1. Load System Configuration
  prefs.begin("config", true);             
  config.tzRegion      = prefs.getString("tzRegion",  DEFAULT_TZREGION);
  config.mdnsName      = prefs.getString("mdnsName",  DEFAULT_MDNSNAME);
  config.wifiMode      = prefs.getString("wifiMode",  DEFAULT_WIFIMODE);
  config.staSSID       = prefs.getString("staSSID",   DEFAULT_STASSID);
  config.staPass       = prefs.getString("staPass",   DEFAULT_STAPASS);
  config.webUser       = prefs.getString("webUser",   DEFAULT_WEBUSER);
  config.webPass       = prefs.getString("webPass",   DEFAULT_WEBPASS);
  config.apSSID        = prefs.getString("apSSID",    DEFAULT_APSSID);
  config.apPass        = prefs.getString("apPass",    DEFAULT_APPASS);
  config.mqttTopic     = prefs.getString("mqttTopic", DEFAULT_MQTTTOPIC);
  config.mqttPass      = prefs.getString("mqttPass",  DEFAULT_MQTTPASS);
  config.mqttUser      = prefs.getString("mqttUser",  DEFAULT_MQTTUSER);
  config.mqttDNS       = prefs.getString("mqttDNS",   DEFAULT_MQTTDNS);
  config.mqttIP        = prefs.getString("mqttIP",    DEFAULT_MQTTIP);
  config.rtcTempOffset = prefs.getFloat("rtcTempOffset", 0.0);
  prefs.end();

  // 2. Load Unit Labels (0 to 16)
  prefs.begin("units", true);              
  for (int i = 0; i < maxUnits; i++) { 
    units[i].number = i; 
    
    // Default name logic: Index 0 is "Group", others are "Unit X"
    String defName = (i == 0) ? "Group" : "Unit " + String(i);
    
    units[i].name = prefs.getString(("uName" + String(i)).c_str(), defName);
    units[i].mac  = prefs.getString(("uMac" + String(i)).c_str(), "Unknown");
    
    units[i].state = "?";
    units[i].ack   = 0;
  }
  prefs.end();

  // 3. NEW/RESTORED: Load Master Controllers (External Controllers)
  prefs.begin("masters", true);            
  for (int i = 0; i < maxMasters; i++) {
    // Keep 1:1 mapping for masters as well
    masters[i].number = i;
    masters[i].name = prefs.getString(("mName" + String(i)).c_str(), 
                                      "Controller " + String(i));
    masters[i].mac  = prefs.getString(("mMac" + String(i)).c_str(), 
                                      "Unknown");
    masters[i].state = "?";
  }
  prefs.end();
  DEBUG_PRINTF("[LOAD NVS] %d Masters loaded.\n", maxMasters);

  // 4. Group Membership (Internal List)
  prefs.begin("group_reg", true);
  for (int i = 0; i < maxGroupMembers; i++) {
    groupMembers[i].mac = prefs.getString(("gMac" + String(i)).c_str(), "");
    groupMembers[i].name = prefs.getString(("gName" + String(i)).c_str(), "N.A.");
  }
  prefs.end();

  // 5. Load Schedules (Units 0 to 16)
  prefs.begin("schedule", true);           
  for (int u = 0; u < maxUnits; u++) {            
    for (int d = 0; d < 7; d++) {                 
      char key[16];
      sprintf(key, "u%d_d%d", u, d);              
      String raw = prefs.getString(key, "");
      parseStringToRAM(u, d, raw);
    }
  }
  prefs.end();
  
  DEBUG_PRINTLN(F("[LOAD NVS] All data (Configs, Units, Masters, Schedules) loaded."));
}
//---4==========================================================================
//+++5==========================================================================
// factoryRST
//==============================================================================
// Purpose:
//   Perform a complete factory reset by reinitializing all NVS namespaces
//   and resetting ESP-NOW sequence numbers to default values. This restores
//   the system to factory-fresh state while preserving the NVS partition.
//
// Behavior:
//   1. Call initNVS() to reset all configuration namespaces:
//      - Config: System settings, WiFi, MQTT to defaults
//      - Units: Clear all unit registrations (MAC = "Unknown")
//      - Masters: Clear all master controller registrations (MAC = "Unknown")
//      - Schedule: Wipe all schedules (NVS and RAM)
//   
//   2. Call initSeqNum() to reset ESP-NOW message counter:
//      - Resets sequence number to 0 in NVS
//      - Ensures fresh start for ESP-NOW security
//
// Data Reset:
//   Configuration:
//   - Timezone → DEFAULT_TZREGION (e.g., "CET")
//   - mDNS name → DEFAULT_MDNSNAME (e.g., "house_scheduler")
//   - WiFi mode → DEFAULT_WIFIMODE ("AP")
//   - WiFi credentials → Empty (DEFAULT_STASSID/STAPASS)
//   - Web login → DEFAULT_WEBUSER/WEBPASS ("admin"/"admin")
//   - MQTT settings → Default broker/topic/credentials
//   
//   Registrations:
//   - All 16 units → "Unit 1", "Unit 2", etc. with MAC "Unknown"
//   - All 5 masters → "Controller 1", "Controller 2", etc. with MAC "Unknown"
//   
//   Automation:
//   - All schedules erased (no events configured)
//   
//   Security:
//   - ESP-NOW sequence number → 0
//
// Use Case:
//   - User-initiated factory reset from web interface
//   - Firmware version mismatch (called by validateVersion)
//   - Recovery from corrupted configuration
//   - Preparing device for new deployment
//
// Called By:
//   - validateVersion() - on firmware version mismatch
//   - Web interface reset handler (if implemented)
//   - Recovery/diagnostic procedures
//
// Important Notes:
//   - Does NOT erase NVS flash (unlike formatNVSUnconditionally)
//   - Does NOT restart the system automatically
//   - Only resets data to defaults, partition structure unchanged
//   - Caller must call loadNVS() afterward to sync RAM
//   - System should be restarted after this operation
//
// Difference from formatNVSUnconditionally():
//   formatNVSUnconditionally() → Low-level flash erase (destructive)
//   factoryRST()              → High-level data reset (writes defaults)
//
// Post-Conditions:
//   - NVS contains valid factory default values
//   - RAM structures still contain OLD data (until loadNVS called)
//   - System functional but needs restart to apply changes
//   - No units/masters registered, no schedules active
//
// Typical Call Sequence:
//   initNVS();           // Init the default configration
//   loadNVS();           // Sync RAM with new defaults
//   ESP.restart();       // Restart to apply configuration
//==============================================================================
void factoryRST() {
  DEBUG_PRINTLN(F("[FACTORY RESET] Performing full system wipe..."));
  //formatNVSUnconditionally ();
  initNVS();
  initSeqNum();
  DEBUG_PRINTLN(F("[FACTORY RESET] All namespaces (Config, Units, Seq, Sched) are at defaults."));
}
//---5==========================================================================
//==============================================================================
//                         SEQUENCE NUMBER MANAGEMENT
//==============================================================================
//+++6==========================================================================
// initSeqNum
//==============================================================================
// Purpose:
//   Reset the ESP-NOW message sequence number to zero in NVS.
//   This initializes the security counter used to prevent replay attacks
//   in wireless communication with slave units.
//
// Behavior:
//   1. Open "seq" namespace in write mode
//   2. Write 0 to the "seqNum" key (64-bit unsigned long)
//   3. Close namespace
//
// ESP-NOW Sequence Number Explained:
//   - Each ESP-NOW message contains a scrambled sequence number
//   - Sequence increments with every transmitted message
//   - Slaves verify sequence to detect replayed/duplicated commands
//   - Prevents malicious replay attacks on wireless commands
//   - Sequence must be synchronized between master and slaves
//
// Use Case:
//   - Factory reset operations (called by factoryRST)
//   - First-time system initialization
//   - Recovery from sequence number corruption
//   - Resetting security state after slave re-pairing
//
// Security Implications:
//   - Resetting to 0 invalidates all previously sent commands
//   - Slaves paired before reset may reject messages (stale sequence)
//   - Should only be reset during full system reset or re-pairing
//   - Not recommended during normal operation
//
// Called By:
//   - factoryRST() - during complete factory reset
//   - First boot initialization (if no sequence exists)
//
// Related Functions:
//   - loadSeqNum() - Loads sequence from NVS at startup
//   - saveSeqNum() - Saves current sequence periodically
//   - fnv1a64_scramble() - Scrambles sequence for transmission
//
// NVS Structure:
//   Namespace: "seq"
//   Key:       "seqNum"
//   Type:      uint64_t (8 bytes)
//   Value:     0
//
// Post-Conditions:
//   - NVS "seq:seqNum" = 0
//   - seqNum RAM variable is NOT updated - caller must ensure RAM sync
//   - Message counter reset for ESP-NOW security on next loadSeqNum()
//
// Notes:
//   - Does not modify seqNum global variable - RAM sync via loadSeqNum()
//   - Sequence will increment from 0 on next broadcast after reload
//   - saveInterval controls how often sequence is persisted
//   - sequenceOffset may be added at startup (see loadSeqNum)
//==============================================================================
void initSeqNum() {
  prefs.begin("seq", false);              
  prefs.putULong64("seqNum", 0); 
  prefs.end();                            
  DEBUG_PRINTLN("[INIT SEQUENCE] Zeroed sequence number in NVS");
}
//---6==========================================================================
//+++7==========================================================================
// loadSeqNum
//==============================================================================
// Purpose:
//   Load the ESP-NOW message sequence number from NVS and advance it by
//   a safety offset to prevent replay attacks after power cycles or crashes.
//   This ensures message uniqueness across system restarts.
//
// Behavior:
//   1. Open "seq" namespace in write mode
//   2. Read stored sequence number from NVS (default to 0 if not found)
//   3. Add sequenceOffset (typically 25) to create safety gap
//   4. Store result in global seqNum variable
//   5. Close namespace
//   6. Call saveSeqNum() to persist the new advanced value
//
// Why Add sequenceOffset?
//   Problem:
//   - System crash/power loss before saveSeqNum() is called
//   - RAM sequence counter lost, but slaves remember last sequence
//   - If we restart at old NVS value, slaves reject "old" messages
//   
//   Solution:
//   - Add offset (e.g., 25) on every boot
//   - Guarantees new sequence > any sent before crash
//   - Creates safety gap even if last save was 20 messages ago
//   - Prevents slaves from rejecting commands after restart
//
// Example Scenario:
//   Before Crash:
//   - NVS seqNum = 1000 (last saved 20 messages ago)
//   - RAM seqNum = 1020 (current value)
//   - System crashes, RAM lost
//   
//   After Restart:
//   - Load 1000 from NVS
//   - Add offset: 1000 + 25 = 1025
//   - Save 1025 back to NVS
//   - Next message uses 1026 (safely > 1020)
//
// Use Case:
//   - System startup (called from setup())
//   - After factory reset (sequence at 0 + offset)
//   - Recovery from power loss or crash
//
// Called By:
//   - setup() - during system initialization
//   - After initSeqNum() has created the NVS entry
//
// Global Variable Modified:
//   - seqNum (uint64_t) - Set to NVS value + sequenceOffset
//
// Related Constants:
//   - sequenceOffset (typically 25) - Safety gap added on boot
//   - saveInterval (typically 20) - How often sequence is saved
//
// Security Benefits:
//   - Prevents replay attacks after restart
//   - Ensures message uniqueness across power cycles
//   - Protects against "stuck" slaves with old sequence expectations
//   - Accounts for unsaved messages in RAM before crash
//
// NVS Structure:
//   Namespace: "seq"
//   Key:       "seqNum"
//   Type:      uint64_t (getULong64 - consistent with initSeqNum write)
//   Read:      Last saved value
//   Write:     Last saved value + sequenceOffset
//
// Post-Conditions:
//   - seqNum = (NVS value) + sequenceOffset
//   - NVS updated with new advanced sequence
//   - Safe to begin ESP-NOW transmissions
//
// Notes:
//   - Uses getULong64 (64-bit) consistent with initSeqNum/saveSeqNum
//   - Immediately saves advanced value back to NVS via saveSeqNum()
//   - Offset should be > saveInterval to guarantee safety
//   - Sequence wraps at UINT64_MAX (very large, practically unlimited)
//==============================================================================
void loadSeqNum() {
    prefs.begin("seq", false);
    seqNum = prefs.getULong64("seqNum", 0) + sequenceOffset;  
    prefs.end();
    saveSeqNum();
    DEBUG_PRINTF("[LOAD SEQUENCE] Sequence Number loaded and advanced to: %llu\n", seqNum);
}
//---7==========================================================================
//+++8==========================================================================
// saveSeqNum
//==============================================================================
// Purpose:
//   Persist the current ESP-NOW message sequence number from RAM to NVS.
//   This creates a checkpoint that can be recovered after power loss or crash,
//   working together with loadSeqNum() to maintain message security.
//
// Behavior:
//   1. Open "seq" namespace in write mode
//   2. Write current seqNum value to "seqNum" key (64-bit unsigned long)
//   3. Close namespace
//   4. Log the saved sequence number
//
// When Called:
//   This function is NOT called after every message transmission due to
//   flash wear concerns. Instead, it's called strategically:
//   
//   - During loadSeqNum() - After advancing on boot
//   - Periodically during operation - Every saveInterval messages (typically 20)
//   - During critical state changes - Before major operations
//
// Flash Wear Optimization:
//   Problem:
//   - NVS flash has limited write cycles (~100,000)
//   - Saving after each message would quickly wear out flash
//   - High-frequency messaging could destroy flash in days
//   
//   Solution:
//   - Save only every saveInterval messages (e.g., every 20)
//   - Use sequenceOffset on boot to bridge the gap
//   - Balances persistence with flash longevity
//
// Example Operation:
//   Message Sequence:
//   - seqNum = 1000 → Send message (no save)
//   - seqNum = 1001 → Send message (no save)
//   - ...
//   - seqNum = 1019 → Send message (no save)
//   - seqNum = 1020 → Send message + saveSeqNum() ✓
//   - seqNum = 1021 → Send message (no save)
//   
//   If crash at 1025:
//   - NVS has 1020 saved
//   - On reboot: load 1020 + 25 offset = 1045
//   - Safe: 1045 > 1025 (last sent before crash)
//
// Use Case:
//   - Checkpoint after every saveInterval messages
//   - Create recovery point for crash/power loss scenarios
//   - Persist sequence after significant advancement
//
// Called By:
//   - loadSeqNum() - Immediately after advancing on boot
//   - broadcastSlave() or similar - After saveInterval messages
//   - Critical state changes requiring persistence
//
// Global Variable Read:
//   - seqNum (uint64_t) - Current sequence counter in RAM
//
// NVS Structure:
//   Namespace: "seq"
//   Key:       "seqNum"
//   Type:      uint64_t (putULong64 - consistent with loadSeqNum read)
//   Value:     Current seqNum from RAM
//
// Flash Wear Analysis:
//   Assumptions:
//   - 100,000 NVS write cycles typical flash lifetime
//   - saveInterval = 20 messages
//   - 1000 messages/day typical usage
//   
//   Calculation:
//   - Saves per day: 1000 / 20 = 50 writes
//   - Flash lifetime: 100,000 / 50 = 2,000 days (~5.5 years)
//   
//   Conclusion: Acceptable wear with saveInterval optimization
//
// Post-Conditions:
//   - NVS "seq:seqNum" = current seqNum value
//   - Flash written (wear cycle consumed)
//   - Recovery point established for crash scenarios
//
// Related Constants:
//   - saveInterval (typically 20) - How often this is called
//   - sequenceOffset (typically 25) - Must be > saveInterval for safety
//
// Notes:
//   - Called sparingly to preserve flash lifetime
//   - Works with loadSeqNum() offset mechanism for crash recovery
//   - Uses putULong64 (64-bit) consistent with initSeqNum/loadSeqNum
//   - No validation or bounds checking performed
//==============================================================================
void saveSeqNum() {
    prefs.begin("seq", false);
    prefs.putULong64("seqNum", seqNum); 
    prefs.end();  
    DEBUG_PRINTF("[SAVE SEQUENCE] Sequence %llu stored in 'seq' namespace\n", seqNum);
}
//---8==========================================================================
//==============================================================================
//                         SECURITY - SCRAMBLING
//==============================================================================
//+++9==========================================================================
// fnv1a64_scramble
//==============================================================================
// Purpose:
//   Generate a cryptographically scrambled 64-bit hash from a sequence number
//   and MAC address using the FNV-1a (Fowler-Noll-Vo) hashing algorithm.
//   This prevents replay attacks and message forgery in ESP-NOW communication.
//
// Algorithm: FNV-1a (Fowler-Noll-Vo variant 1a)
//   - Well-established non-cryptographic hash function
//   - Fast computation suitable for embedded systems
//   - Good avalanche properties (small input changes → large output changes)
//   - Deterministic (same inputs always produce same output)
//
// Parameters:
//   seq - Incrementing sequence number (changes with each message)
//   mac - 6-byte MAC address of sender (unique device identifier)
//
// Returns:
//   64-bit scrambled hash value unique to this seq+mac combination
//
// Security Model:
//   Problem:
//   - ESP-NOW messages are wireless and can be intercepted
//   - Attacker could replay old messages to master control devices
//   - Simple sequence numbers are predictable
//   
//   Solution:
//   - Scramble sequence with device MAC address
//   - Each device produces different hash for same sequence
//   - Attacker cannot forge valid hashes without knowing algorithm
//   - Slaves verify hash matches expected scramble pattern
//
// Behavior:
//   1. Initialize hash with FNV offset basis (0xcbf29ce484222325)
//   2. Mix in 6 bytes of MAC address:
//      - XOR each MAC byte with hash
//      - Multiply by FNV prime (0x100000001b3)
//   3. Mix in 8 bytes of sequence number (LSB to MSB):
//      - Extract each byte using bit shifts
//      - XOR with hash
//      - Multiply by FNV prime
//   4. Return final 64-bit scrambled hash
//
// FNV-1a Constants:
//   FNV_OFFSET_BASIS = 0xcbf29ce484222325
//   - Starting hash value (64-bit FNV offset basis)
//   - Chosen for good distribution properties
//   
//   FNV_PRIME = 0x100000001b3
//   - Multiplication factor (64-bit FNV prime)
//   - Chosen for optimal avalanche effect
//
// Example:
//   Input:
//   - seq = 1025
//   - mac = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF}
//   
//   Output:
//   - hash = 0x1a2b3c4d5e6f7890 (example scrambled value)
//   
//   Same seq but different MAC → completely different hash
//   Different seq, same MAC → completely different hash
//
// Use Case:
//   - Called before every ESP-NOW message transmission
//   - Slave units perform same scramble and compare hashes
//   - Prevents unauthorized commands from unknown devices
//   - Detects replayed messages (old sequence → wrong hash)
//
// Called By:
//   - broadcastSlave() - Before sending master control commands
//   - ESP-NOW message preparation functions
//
// Security Strength:
//   Level: Light obfuscation / replay prevention
//   - NOT cryptographically secure encryption
//   - Prevents casual attacks and replay
//   - Vulnerable to sophisticated attackers with code access
//   - Sufficient for home automation (low threat model)
//   
//   Advantages:
//   - Fast computation on ESP32
//   - No key management complexity
//   - Deterministic verification
//   
//   Limitations:
//   - Algorithm visible in source code
//   - No secret key involved
//   - Vulnerable if attacker has matching firmware
//
// Verification Process (Slave Side):
//   1. Slave receives message with scrambled hash
//   2. Extracts embedded sequence number from message
//   3. Runs same fnv1a64_scramble(seq, master_mac)
//   4. Compares computed hash with received hash
//   5. Accepts message only if hashes match
//   6. Verifies sequence > last_received to prevent replay
//
// Why Mix MAC Address?
//   - Binds hash to specific device
//   - Prevents cross-device message replay
//   - Different masters produce different hashes
//   - Slaves can verify message came from registered master
//
// Performance:
//   - 14 iterations total (6 MAC bytes + 8 seq bytes)
//   - Simple XOR and multiply operations
//   - Executes in microseconds on ESP32
//   - Negligible overhead for message transmission
//
// Notes:
//   - FNV-1a is NOT a cryptographic hash (no security proof)
//   - Adequate for IoT device authentication in home networks
//   - Master and slave must use identical algorithm
//   - Hash collision probability is astronomically low
//   - For higher security, consider AES encryption
//
// References:
//   FNV Hash: http://www.isthe.com/chongo/tech/comp/fnv/
//==============================================================================
uint64_t fnv1a64_scramble(uint64_t seq) {
    const uint64_t FNV_PRIME = 0x100000001b3;
    
    // Start exactly where initMacIDs() left off
    uint64_t hash = masterHashBasis; 

    // Mix in only the 8 bytes of the sequence number
    for (int i = 0; i < 8; i++) {
        hash ^= (seq >> (8 * i)) & 0xFF;
        hash *= FNV_PRIME;
    }
    DEBUG_PRINT ("[SCRAMBLE] Hash value: ");
    DEBUG_PRINTLN (hash);
    return hash;
}
//---9==========================================================================
//==============================================================================
//                         GPIO INITIALIZATION
//==============================================================================
//+++10=========================================================================
// init_gpio
//==============================================================================
// Purpose:
//   Initialize GPIO pins for hardware control (status LED and reset button)
//   using ESP-IDF low-level GPIO driver. Configures electrical properties,
//   direction, and initial states.
//
// Hardware Configuration:
//   STATUS_LED (GPIO_NUM_2):
//   - Mode: Output
//   - Initial state: HIGH (LED OFF - active low)
//   - Pull-up: Disabled
//   - Pull-down: Disabled
//   - Interrupts: Disabled
//   
//   RESET_BTN (GPIO_NUM_1):
//   - Mode: Input
//   - Pull-up: Enabled (button pulls to GND when pressed)
//   - Pull-down: Disabled
//   - Interrupts: Disabled (polled by buttonTask instead)
//
// Behavior:
//   1. Configure STATUS_LED:
//      - Create gpio_config_t structure with output settings
//      - Call gpio_config() to apply configuration
//      - Set initial level to 1 (HIGH = LED OFF)
//      
//   2. Configure RESET_BTN:
//      - Create gpio_config_t structure with input settings
//      - Enable internal pull-up resistor
//      - Call gpio_config() to apply configuration
//
// Pin Configuration Details:
//   STATUS_LED Logic:
//   - Active LOW (common cathode LED or inverted driver)
//   - HIGH (1) → LED OFF
//   - LOW (0) → LED ON
//   - Controlled by ledTask() FreeRTOS task
//   
//   RESET_BTN Logic:
//   - Active LOW with pull-up resistor
//   - Not pressed: Pin reads HIGH (pulled up to 3.3V)
//   - Pressed: Pin reads LOW (button connects to GND)
//   - Monitored by buttonTask() FreeRTOS task
//
// gpio_config_t Structure Fields:
//   pin_bit_mask:
//   - Bitmask of pins to configure
//   - (1ULL << pin) creates mask for single pin
//   - ULL ensures 64-bit width for GPIO 32-63 support
//   
//   mode:
//   - GPIO_MODE_OUTPUT: Pin drives logic levels
//   - GPIO_MODE_INPUT: Pin reads logic levels
//   
//   pull_up_en:
//   - GPIO_PULLUP_ENABLE: Internal ~45kΩ resistor to 3.3V
//   - GPIO_PULLUP_DISABLE: No pull-up resistor
//   
//   pull_down_en:
//   - GPIO_PULLDOWN_ENABLE: Internal ~45kΩ resistor to GND
//   - GPIO_PULLDOWN_DISABLE: No pull-down resistor
//   
//   intr_type:
//   - GPIO_INTR_DISABLE: No interrupts (polling mode)
//   - Could use GPIO_INTR_NEGEDGE for button if interrupt-driven
//
// Use Case:
//   - System initialization during setup()
//   - Must be called before ledTask() or buttonTask() start
//   - One-time configuration at boot
//
// Called By:
//   - setup() - Early in boot sequence before task creation
//
// Electrical Characteristics:
//   LED Output:
//   - Drive strength: Default (~20mA capable)
//   - Voltage: 3.3V logic level
//   - Current limiting: External resistor required
//   
//   Button Input:
//   - Pull-up current: ~70μA typical
//   - Input threshold: ~1.65V (50% of VDD)
//   - Debouncing: Handled in buttonTask()
//
// Why Static Function?
//   - Internal linkage (not visible to other files)
//   - Prevents naming conflicts
//   - Called only from this file during setup
//
// Why Not Use Arduino pinMode()?
//   - Direct ESP-IDF GPIO driver for finer control
//   - Explicitly configure all electrical properties
//   - Better for understanding hardware behavior
//   - More portable across ESP-IDF projects
//
// Task Interaction:
//   After init_gpio() completes:
//   - ledTask() controls STATUS_LED state (blink patterns)
//   - buttonTask() polls RESET_BTN state (press detection)
//   - Both tasks assume GPIO is already configured
//
// Safety Notes:
//   - Initial LED state is OFF (prevents glitch during boot)
//   - Pull-up on button prevents floating input noise
//   - No interrupts avoid race conditions during init
//
// Post-Conditions:
//   - STATUS_LED pin configured as output, set HIGH (OFF)
//   - RESET_BTN pin configured as input with pull-up
//   - GPIO driver initialized for both pins
//   - Pins ready for FreeRTOS task control
//
// Debugging:
//   - Debug output shows pin numbers and configuration
//   - Verify correct pins with multimeter or oscilloscope
//   - LED should be OFF after init (measure ~3.3V on pin)
//   - Button should read HIGH when not pressed
//
// Notes:
//   - Function declared static (file-local scope)
//   - Uses ESP-IDF gpio_config() not Arduino digitalWrite()
//   - Pin numbers defined in hardware constants section
//   - Configuration persists until power cycle or reconfiguration
//==============================================================================
static void init_gpio(void) {
    gpio_config_t led_conf = {
        .pin_bit_mask = (1ULL << STATUS_LED),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&led_conf);
    gpio_set_level(STATUS_LED, 1);
    DEBUG_PRINTF("[INIT GPIO] LED pin %d initialized, set OFF\n", STATUS_LED);
    gpio_config_t btn_conf = {
        .pin_bit_mask = (1ULL << RESET_BTN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&btn_conf);
    DEBUG_PRINTF("[INIT GPIO] Button pin %d initialized, pull-up enabled\n", RESET_BTN);
}
//---10=========================================================================

//==============================================================================
//                         LED TASK
//==============================================================================
//+++11=========================================================================
// ledTask
//==============================================================================
// Purpose:
//   FreeRTOS task that controls the status LED to provide visual feedback
//   about system state. Implements different patterns for various operational
//   modes and error conditions.
//
// Task Properties:
//   Type:      Infinite loop FreeRTOS task
//   Priority:  1 (low priority)
//   Stack:     2048 bytes
//   Core:      1 (pinned to core 1)
//   Parameter: pvParameter (unused, required by FreeRTOS)
//
// LED Behavior Patterns (Priority Order):
//   Priority 1 & 2: FAST BLINK (Reset Acknowledgment / AP Mode)
//      - Condition: resetState == RESET_WAIT_SECOND_PRESS OR
//                   config.wifiMode == "AP"
//      - Pattern: Toggle every BLINK_PERIOD_RESET_ACK ms (200ms, 5 Hz)
//      - Meaning: Waiting for second reset button press, or device
//                 running in standalone AP mode (no router)
//      - Action: Set period = BLINK_PERIOD_RESET_ACK, fall through to
//                toggle logic below (no continue)
//
//   Priority 3: SOS PATTERN (Critical System Error)
//      - Condition: !isEspNowActive OR !isClockSynced
//      - Pattern: SOS Morse code pattern (via ledSOS function)
//      - Meaning: ESP-NOW inactive or clock not synchronized
//      - Action: Call ledSOS(), wait 1000ms, continue (skip rest of loop)
//
//   Priority 4: SOLID ON (Normal Operation)
//      - Condition: period == 0 (none of the above conditions met)
//      - Pattern: Continuous ON (LED stays lit)
//      - Action: Set LED ON (LOW), handle MQTT flash if needed, wait 500ms
//
//   MQTT Flash Override (conditional):
//      - Condition: mqttFlash == true AND isSchedulerRunning
//      - Pattern: Brief flash (MQTT_FLASH_TIME_MS OFF then back ON)
//      - Meaning: MQTT message sent/received
//      - Only executed in Priority 4 (normal operation, period == 0)
//
// Behavior Logic Flow:
//   Each iteration:
//   1. Check Priority 1 & 2 (reset or AP mode):
//      - If true: set period = BLINK_PERIOD_RESET_ACK, fall through
//   2. Check Priority 3 (system error):
//      - If true: call ledSOS(), wait 1s, continue to next iteration
//   3. If period > 0 (Priorities 1 & 2):
//      - Toggle ledState, set GPIO accordingly, delay period ms
//   4. If period == 0 (Priority 4):
//      - Set LED ON, check MQTT flash condition, delay 500ms
//
// LED State Logic (Active LOW):
//   - gpio_set_level(STATUS_LED, 0) → LED ON
//   - gpio_set_level(STATUS_LED, 1) → LED OFF
//
// State Priority (High to Low):
//   1 & 2. Reset acknowledgment / AP mode (fast blink)
//   3.     System error (ESP-NOW or clock not ready) — SOS pattern
//   4.     Normal operation (solid ON)
//   5.     MQTT activity flash (overlay on normal operation only)
//
// Global Variables Read:
//   - resetState (ResetState enum)  - Button state machine
//   - config.wifiMode (String)      - "AP" or "STA"
//   - mqttFlash (volatile bool)     - MQTT activity indicator
//   - isEspNowActive (bool)         - ESP-NOW operational status
//   - isClockSynced (bool)          - System time synchronization status
//   - isSchedulerRunning (bool)     - Scheduler operational status
//
// Global Variables Modified:
//   - mqttFlash - Cleared after flash event
//
// Timing Constants:
//   BLINK_PERIOD_RESET_ACK:  200ms  (fast blink for reset and AP mode)
//   MQTT_FLASH_TIME_MS:      variable (MQTT flash duration)
//   Normal operation wait:   500ms  (solid ON loop delay)
//   SOS pattern interval:    1000ms (delay between SOS repetitions)
//
// Use Case:
//   Visual Status Indication:
//   - Fast blink:    AP mode OR reset confirmation pending
//   - SOS pattern:   ESP-NOW inactive or clock not synchronized
//   - Steady ON:     Normal operation, all systems healthy
//   - Brief flicker: MQTT message activity (only in normal mode)
//
// Notes:
//   - pvParameter unused (FreeRTOS signature requirement)
//   - ledState used for toggle logic in Priorities 1 & 2
//   - Priority 3 uses continue to skip toggle/solid logic
//   - Priorities 1 & 2 share the same condition block and blink period
//   - MQTT flash condition simplified: only checks mqttFlash and
//     isSchedulerRunning (no resetState or wifiMode guard)
//   - ledSOS() handles its own timing internally
//==============================================================================
void ledTask(void *pvParameter) {
    bool ledState = false;

    while (1) {
        int period = 0;

        // Priority 1 & 2: Set the blink speed
        if (resetState == RESET_WAIT_SECOND_PRESS || config.wifiMode == "AP") {
            period = BLINK_PERIOD_RESET_ACK; 
            // DO NOT continue here; let the code below handle the toggling
        }
        // Priority 3: Special Pattern
        else if (!isEspNowActive || !isClockSynced) {
            ledSOS(); 
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue; // This is okay because ledSOS handles its own timing
        }

        // --- Execute the Blink/Solid Logic ---
        if (period > 0) {
            // Toggling logic for Priorities 1 & 2
            ledState = !ledState;
            gpio_set_level(STATUS_LED, ledState ? 1 : 0);
            vTaskDelay(pdMS_TO_TICKS(period)); 
        } 
        else {
            // Priority 4: No issues, Solid ON
            gpio_set_level(STATUS_LED, 0); 
            
            // Handle MQTT Flash override only in this state
            if (mqttFlash && isSchedulerRunning) {
                gpio_set_level(STATUS_LED, 1); // Flash OFF
                vTaskDelay(pdMS_TO_TICKS(MQTT_FLASH_TIME_MS));
                gpio_set_level(STATUS_LED, 0); // Back ON
                mqttFlash = false;
            }
            
            vTaskDelay(pdMS_TO_TICKS(500)); // Small delay to prevent CPU hogging
        }
    }
}
//---11=========================================================================

//+++12=========================================================================
// ledSOS
//==============================================================================
// Purpose:
//   Flash the status LED in the international SOS Morse code distress pattern
//   (· · · — — — · · ·) to indicate a critical system error or emergency state.
//   This is a blocking function that halts normal execution.
//
// Morse Code Pattern: S.O.S
//   S: · · ·     (three short flashes - dit dit dit)
//   O: — — —     (three long flashes - dah dah dah)
//   S: · · ·     (three short flashes - dit dit dit)
//
// Behavior:
//   1. Flash "S" - Three short pulses:
//      - Loop 3 times:
//        • LED ON (LOW) for 200ms
//        • LED OFF (HIGH) for 200ms
//   
//   2. Flash "O" - Three long pulses:
//      - Loop 3 times:
//        • LED ON (LOW) for 600ms (3x dit length)
//        • LED OFF (HIGH) for 200ms
//   
//   3. Flash "S" - Three short pulses:
//      - Loop 3 times:
//        • LED ON (LOW) for 200ms
//        • LED OFF (HIGH) for 200ms
//   
//   4. Pause 1000ms before returning
//
// Total Duration:
//   S: (200 + 200) × 3 = 1200ms
//   O: (600 + 200) × 3 = 2400ms
//   S: (200 + 200) × 3 = 1200ms
//   Pause:             = 1000ms
//   ─────────────────────────────
//   Total:             = 5800ms (~6 seconds)
//
// Visual Pattern:
//   · · ·   — — —   · · ·   [pause]
//   ↑       ↑       ↑
//   S       O       S
//   Short   Long    Short
//
// Use Case:
//   Critical Error Signaling:
//   - Fatal system errors (unrecoverable crashes)
//   - Hardware initialization failures
//   - Memory allocation failures
//   - Watchdog timer about to trigger
//   - Any condition requiring immediate attention
//
// Typical Usage:
//   if (critical_error_detected) {
//       DEBUG_PRINTLN("CRITICAL ERROR - Flashing SOS");
//       while(1) {
//           ledSOS();  // Loop forever flashing SOS
//       }
//   }
//
// LED State Logic (Active LOW):
//   - gpio_set_level(STATUS_LED, 0) → LED ON  (flash visible)
//   - gpio_set_level(STATUS_LED, 1) → LED OFF (pause between flashes)
//
// Why Blocking Function?
//   Design Decision:
//   - SOS indicates CRITICAL emergency
//   - System should halt normal operation
//   - User must see and acknowledge problem
//   - Prevents corrupt state from continuing
//   - Forces attention to fatal error
//
// Called By:
//   - Error handlers during critical failures
//   - Typically in infinite loop for continuous signaling
//   - Not called during normal operation
//
// Interrupt Safety:
//   - Uses vTaskDelay (FreeRTOS scheduler friendly)
//   - Can be called from task context
//   - NOT safe from ISR (uses task delays)
//   - Blocks calling task for ~6 seconds
//
// Why Not Use ledTask()?
//   - ledTask runs continuously in background
//   - SOS must be unmistakable and immediate
//   - Needs to override all other LED patterns
//   - Blocking behavior ensures visibility
//   - Indicates system is NOT operating normally
//
//
// Debugging with SOS:
//   If SOS Pattern Seen:
//   1. Check serial debug output for error message
//   2. Note when pattern started (boot? runtime?)
//   3. Check power supply stability
//   4. Review recent code changes
//   5. Inspect hardware connections
//   6. Check for stack overflow or heap exhaustion
//
// Comparison to Other Patterns:
//   Normal solid ON:     Healthy operation
//   Fast blink (200ms):  AP mode or reset pending
//   SOS pattern:         CRITICAL ERROR - system halted
//
//==============================================================================
void ledSOS() {
    for (int i = 0; i < 3; i++) {  
        gpio_set_level(STATUS_LED, 0);  
        vTaskDelay(pdMS_TO_TICKS(200));  
        gpio_set_level(STATUS_LED, 1);  
        vTaskDelay(pdMS_TO_TICKS(200));  
    }
    for (int i = 0; i < 3; i++) {  
        gpio_set_level(STATUS_LED, 0);  
        vTaskDelay(pdMS_TO_TICKS(600));  
        gpio_set_level(STATUS_LED, 1);  
        vTaskDelay(pdMS_TO_TICKS(200));  
    }
    for (int i = 0; i < 3; i++) {  
        gpio_set_level(STATUS_LED, 0);  
        vTaskDelay(pdMS_TO_TICKS(200));  
        gpio_set_level(STATUS_LED, 1);  
        vTaskDelay(pdMS_TO_TICKS(200));  
    }
    vTaskDelay(pdMS_TO_TICKS(1000));  
}
//---12=========================================================================

//==============================================================================
//                         BUTTON TASK
//==============================================================================
//+++13=========================================================================
// buttonTask
//==============================================================================
// Purpose:
//   FreeRTOS task that continuously monitors the reset button to detect three
//   types of user interactions: short press (ignored), long press (10s hold),
//   and confirmation press (second press within 2s window). Implements a
//   two-step state machine for factory reset confirmation workflow.
//
// Task Properties:
//   Type:      Infinite loop FreeRTOS task
//   Priority:  2 (higher than LED task)
//   Stack:     2048 bytes
//   Core:      1 (pinned to core 1)
//   Parameter: pvParameter (unused, required by FreeRTOS)
//
// Button Hardware:
//   Active LOW with pull-up:
//   - Not pressed: gpio_get_level() returns 1 (HIGH, pulled to 3.3V)
//   - Pressed:     gpio_get_level() returns 0 (LOW, connected to GND)
//   - Internal pull-up resistor enabled (configured in init_gpio)
//
// State Machine:
//   RESET_IDLE:
//   - Initial state, waiting for button press
//   - LED shows normal operation pattern
//   - No reset action pending
//   
//   RESET_WAIT_SECOND_PRESS:
//   - Triggered after 10-second hold
//   - LED blinks fast (200ms) for confirmation
//   - 2-second window to press again and confirm
//   - Timeout returns to RESET_IDLE
//   - Second press triggers factory reset
//
// Press Detection Logic:
//   1. SHORT PRESS (< 10 seconds):
//      - Press detected and released before timeout
//      - Action: None (ignored)
//   
//   2. LONG PRESS (≥ 10 seconds):
//      - Press held until RESET_HOLD_TIME_MS reached
//      - State changes to RESET_WAIT_SECOND_PRESS
//      - waitingForReleaseAfterLongPress set to prevent
//        immediate confirmation during same press
//      - Action: Enter confirmation mode
//   
//   3. CONFIRMATION PRESS (within 2s window):
//      - Already in RESET_WAIT_SECOND_PRESS state
//      - Button released after long press, then pressed again
//      - Within RESET_CONFIRM_WINDOW_MS (2000ms)
//      - Action: Call factoryRST(), then esp_restart()
//   
//   4. CONFIRMATION TIMEOUT (no second press):
//      - In RESET_WAIT_SECOND_PRESS state
//      - No press within 2000ms window
//      - Timeout check runs unconditionally each loop iteration
//      - Action: Return to RESET_IDLE (cancel)
//
// Timing Constants:
//   RESET_HOLD_TIME_MS:      10000ms (10 seconds) - Long press duration
//   RESET_CONFIRM_WINDOW_MS:  2000ms (2 seconds)  - Confirmation window
//   BLINK_PERIOD_RESET_ACK:    200ms              - LED blink during confirm
//   Loop delay:                 50ms              - Polling interval
//
// Local Variables:
//   pressStart (TickType_t):
//   - Records tick count when button was first pressed
//   - 0 when button not pressed
//   - Used to measure hold duration
//   
//   waitingForReleaseAfterLongPress (bool):
//   - Set true after 10s hold detected
//   - Prevents confirmation during same press
//   - Cleared on button release or timeout
//
// Global Variables Modified:
//   resetState (ResetState enum):
//   - RESET_IDLE → Normal state
//   - RESET_WAIT_SECOND_PRESS → Waiting for confirmation
//   
//   ackStart (TickType_t):
//   - Timestamp when RESET_WAIT_SECOND_PRESS entered
//   - Used to measure confirmation timeout window
//
// Behavior Flow - Long Press Sequence:
//   User Action:                  State Transition:
//   1. Press and hold           → pressStart = current tick
//   2. Hold for 10 seconds      → resetState = RESET_WAIT_SECOND_PRESS
//                               → ackStart = current tick
//                               → waitingForReleaseAfterLongPress = true
//                               → LED starts fast blinking
//   3. Release button           → waitingForReleaseAfterLongPress = false
//   4a. Press again (< 2s)      → factoryRST(), esp_restart()
//   4b. No press (≥ 2s timeout) → resetState = RESET_IDLE, LED normal
//
// Factory Reset Sequence:
//   When Confirmed:
//   1. Log reset action to serial
//   2. Call factoryRST() to clear NVS and write defaults
//   3. Call esp_restart() immediately (no delay)
//   
//   Post-Restart:
//   - System boots with factory defaults
//   - All configuration, registrations, and schedules lost
//
// Visual Feedback (via ledTask):
//   RESET_IDLE:              Normal LED pattern
//   RESET_WAIT_SECOND_PRESS: Fast blink (200ms) — "ready to confirm"
//
// Debouncing:
//   - 50ms task delay provides implicit debounce
//   - 10s hold requirement filters all practical noise
//   - No explicit debounce logic needed
//
// Debug Output:
//   "[BUTTON TASK] Press detected"
//   "[BUTTON TASK] Reset ARMED! Release and press again to confirm."
//   "[BUTTON TASK] Released"
//   "[BUTTON TASK] Second press confirmed! Factory Resetting..."
//   "[BUTTON TASK] Timeout. Reset cancelled."
//
// Use Case:
//   1. Device misconfigured or forgotten password
//   2. User holds button for 10 seconds
//   3. LED starts fast blinking
//   4. User releases and presses again within 2s
//   5. Device resets to factory defaults and restarts
//
// Notes:
//   - Task runs forever, never exits or suspends
//   - pvParameter unused (required by FreeRTOS signature)
//   - Timeout check is unconditional — fires even while button held
//   - Factory reset is IRREVERSIBLE — all user data permanently lost
//==============================================================================
void buttonTask(void *pvParameter) {
    TickType_t pressStart = 0;
    bool waitingForReleaseAfterLongPress = false;
    while (1) {
        int btnState = gpio_get_level(RESET_BTN);
        if (btnState == 0) {  // Button pressed (active LOW)
            if (pressStart == 0) {
                pressStart = xTaskGetTickCount();  
                DEBUG_PRINTF("[BUTTON TASK] Press detected\n");
            }
            if (resetState == RESET_IDLE &&
                (xTaskGetTickCount() - pressStart) >= pdMS_TO_TICKS(RESET_HOLD_TIME_MS)) {
                resetState = RESET_WAIT_SECOND_PRESS;
                ackStart = xTaskGetTickCount();
                waitingForReleaseAfterLongPress = true;
                DEBUG_PRINTF("[BUTTON TASK] Reset ARMED! Release and press again to confirm.\n");
            }
            if (resetState == RESET_WAIT_SECOND_PRESS && !waitingForReleaseAfterLongPress) {
                DEBUG_PRINTF("[BUTTON TASK] Second press confirmed! Factory Resetting...\n");
                factoryRST();
                esp_restart();
            }
        } 
        else { 
            if (pressStart != 0) {
                DEBUG_PRINTF("[BUTTON TASK] Released\n");
                pressStart = 0;
                waitingForReleaseAfterLongPress = false; 
            }
        }
        if (resetState == RESET_WAIT_SECOND_PRESS &&
            (xTaskGetTickCount() - ackStart) > pdMS_TO_TICKS(RESET_CONFIRM_WINDOW_MS)) {
            DEBUG_PRINTF("[BUTTON TASK] Timeout. Reset cancelled.\n");
            resetState = RESET_IDLE;
            waitingForReleaseAfterLongPress = false;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    } 
}
//---13=========================================================================
//+++14=========================================================================
// setupWiFi
//==============================================================================
// Purpose:
//   Configure WiFi subsystem for dual-mode operation (Access Point + Station)
//   while maintaining ESP-NOW compatibility on a fixed channel. Handles both
//   standalone AP mode and router-connected STA mode with proper channel locking.
//
// WiFi Mode Strategy:
//   The system ALWAYS runs an Access Point (AP) for:
//   - Direct device configuration access
//   - Guaranteed connectivity during setup
//   - Fallback if router connection fails
//   
//   Optionally ADDS Station (STA) mode for:
//   - Internet connectivity
//   - MQTT broker communication
//   - NTP time synchronization
//   - Remote access via router network
//
// Critical Channel Constraint:
//   ESP-NOW Requirement:
//   - Master and all slaves must use same WiFi channel
//   - Slaves are locked to ESPNOW_WIFI_CHANNEL (6)
//   - Changing channel breaks all ESP-NOW communication
//   - Router MUST also be on channel 6 for STA mode
//
// Behavior Flow:
//   1. Initial AP Setup (Always):
//      a. Enable AP mode temporarily (clean slate)
//      b. Disconnect and turn off WiFi
//      c. Re-enable AP mode properly
//      d. Start Access Point on channel 6
//      e. Store AP IP address in ipString
//      f. Lock ESP-NOW to channel 6
//      g. Reset flags (staFailedFlag, channelMismatchFlag)
//      NOTE: isEspNowAvailable() is NOT called here —
//            it must wait until after setupESPNOW() sets isEspNowOK
//   
//   2. Optional STA Setup (If config.wifiMode == "STA"):
//      a. Switch to AP+STA dual mode
//      b. Connect to router with SSID/password
//      c. Wait up to 10 seconds for connection (25 × 400ms)
//      d. If successful:
//         - Store STA IP address in ipString
//         - Log connection and IP address
//         - Lock ESP-NOW channel again
//         - Verify router channel matches ESP-NOW channel
//         - Set channelMismatchFlag if incompatible
//         NOTE: channelMismatchFlag is stored here and later
//               checked by isEspNowAvailable() after setupESPNOW()
//      e. If failed:
//         - Set staFailedFlag
//         - Disconnect STA
//         - Revert to AP-only mode
//         - Lock ESP-NOW channel
//
// Channel Locking Mechanism:
//   lockEspNowChannel():
//   - Forces WiFi radio to stay on ESPNOW_WIFI_CHANNEL (6)
//   - Prevents automatic channel switching
//   - Called after every WiFi mode change
//   - Critical for ESP-NOW reliability
//
// Mode Transition Sequence:
//   WIFI_AP → WIFI_OFF → WIFI_AP → (optional) WIFI_AP_STA
//   
//   Why Disconnect/Off/On cycle:
//   - Clears any previous WiFi state
//   - Ensures clean initialization
//   - Prevents AP/STA conflicts
//   - ESP32 WiFi quirk workaround
//
// Access Point Configuration:
//   WiFi.softAP(ssid, password, channel, hidden):
//   - SSID: config.apSSID (e.g., "houseKAKU")
//   - Password: config.apPass (e.g., "12345678")
//   - Channel: ESPNOW_WIFI_CHANNEL (6) - FIXED
//   - Hidden: 0 (SSID visible to users)
//   
//   AP Properties:
//   - IP: 192.168.4.1 (ESP32 default)
//   - DHCP: Enabled (assigns 192.168.4.x to clients)
//   - Subnet: 192.168.4.0/24
//   - Gateway: 192.168.4.1 (this device)
//
// Station Mode Connection:
//   WiFi.begin(ssid, password):
//   - Connects to user's WiFi router
//   - Uses DHCP to obtain IP address
//   - Timeout: 10 seconds (25 retries × 400ms)
//   
//   Connection States:
//   - WL_CONNECTED: Success, IP assigned
//   - Other: Failed (wrong SSID, password, or router offline)
//
// Channel Mismatch Detection:
//   Problem Scenario:
//   - Router on channel 11, ESP-NOW needs channel 6
//   - STA connects successfully to router
//   - ESP32 switches to channel 11 to maintain STA
//   - Slaves on channel 6 cannot receive messages
//   - ESP-NOW communication completely broken
//   
//   Detection:
//   - WiFi.channel() returns current channel after STA connection
//   - Compare with ESPNOW_WIFI_CHANNEL (6)
//   - If mismatch: Set channelMismatchFlag = true
//   - channelMismatchFlag is later evaluated by isEspNowAvailable()
//     after setupESPNOW() completes
//   
//   User Impact:
//   - Internet works, but cannot control slaves
//   - Web interface shows channel mismatch warning
//   - User must change router to channel 6
//
// Error Flags Set:
//   staFailedFlag:
//   - True if STA connection timeout
//   - Causes warning in web interface
//   - User needs to fix SSID/password
//   
//   channelMismatchFlag:
//   - True if router channel ≠ 6
//   - Critical error for ESP-NOW
//   - Checked by isEspNowAvailable() after setupESPNOW()
//   - User must reconfigure router
//
// Global Variables Modified:
//   ipString:                Device IP address (AP or STA)
//   staFailedFlag:           STA connection failed
//   channelMismatchFlag:     Router on wrong channel
//
// Global Variables NOT Modified Here:
//   isEspNowOK:              Set later by setupESPNOW()
//   isEspNowActive:          Set later by isEspNowAvailable()
//                             after both setupWiFi() and setupESPNOW()
//
// Called By:
//   - setup() - During system initialization
//   - After validateVersion() and before setupESPNOW()
//
// Expected Call Sequence in setup():
//   1. setupWiFi()           - sets channelMismatchFlag if needed
//   2. setupESPNOW()         - sets isEspNowOK
//   3. isEspNowAvailable()   - combines both flags into isEspNowActive
//
// Network Interfaces After Success:
//   AP Mode (Always):
//   - Interface: softAP (WIFI_IF_AP)
//   - IP: 192.168.4.1
//   - Purpose: Direct device access
//   
//   STA Mode (If config.wifiMode == "STA" and connected):
//   - Interface: station (WIFI_IF_STA)
//   - IP: Assigned by router DHCP
//   - Purpose: Internet access
//
// Use Cases:
//   Standalone Mode (AP Only):
//   - Initial setup without WiFi network
//   - Portable operation without router
//   - Configuration via direct connection
//   - ESP-NOW works if no internet but clock is in sync
//   
//   Connected Mode (AP + STA):
//   - Normal operation with internet
//   - MQTT broker communication
//   - NTP time synchronization
//   - Remote access via router
//   - ESP-NOW works only if router on channel 6
//
// Timing Constants:
//   100ms:  Initial mode switch delay
//   200ms:  WiFi OFF/ON cycle delay
//   400ms:  STA connection retry interval
//   10s:    Total STA connection timeout (25 × 400ms)
//
// WiFi Watchdog Interaction:
//   wifiWatchdogTask():
//   - Monitors STA connection after setup
//   - Reconnects if connection lost
//   - Updates globalInternetStatus flag
//   - Does NOT run until after setupWiFi() completes
//
// Failure Recovery:
//   STA Connection Failed:
//   - System reverts to AP-only mode
//   - Device still accessible via AP
//   - No internet features available
//   - User can fix credentials via web interface
//   
//   Channel Mismatch:
//   - STA remains connected (internet works)
//   - ESP-NOW will be disabled after setupESPNOW() and
//     isEspNowAvailable() run (slaves unreachable)
//   - User must change router channel to 6
//   - Or disconnect STA and use AP-only
//
// Security Considerations:
//   AP Password:
//   - Must be 8+ characters (WPA2 requirement)
//   - Default "12345678" should be changed
//   - Visible to anyone in WiFi range
//   
//   STA Password:
//   - Stored in NVS (persistent)
//   - Transmitted encrypted to router
//   - Not visible in web interface (input type="password")
//
// Common Issues:
//   "STA failed – staying AP only":
//   - Wrong SSID or password
//   - Router offline or out of range
//   - Router using WPA3 (ESP32 supports WPA2 only)
//   
//   "CHANNEL MISMATCH":
//   - Router not on channel 6
//   - Most critical issue for system
//   - Must be resolved for ESP-NOW
//   - Check router admin panel
//
// Router Configuration Requirements:
//   For STA + ESP-NOW Mode:
//   1. WiFi channel MUST be set to 6 (manual)
//   2. Auto-channel selection MUST be disabled
//   3. Channel bandwidth: 20MHz (not 40MHz)
//   4. WPA2 security (not WPA3)
//   5. 2.4GHz band (ESP32 doesn't support 5GHz)
//
// Post-Conditions:
//   AP Always Running:
//   - SSID visible to WiFi scanners
//   - IP 192.168.4.1 accessible
//   - Channel locked to 6
//   
//   STA Conditionally Running:
//   - Connected if config.wifiMode == "STA" and successful
//   - Disconnected if timeout
//   
//   Flags Set by This Function:
//   - staFailedFlag indicates connection problems
//   - channelMismatchFlag indicates incompatible router
//   
//   Flags NOT Yet Set (pending setupESPNOW):
//   - isEspNowOK     — set by setupESPNOW()
//   - isEspNowActive — set by isEspNowAvailable() after setupESPNOW()
//
// Notes:
//   - AP mode ALWAYS runs (cannot be disabled)
//   - Channel 6 is hardcoded (ESPNOW_WIFI_CHANNEL)
//   - STA is optional enhancement for internet
//   - Channel mismatch is fatal for ESP-NOW
//   - Function blocks for up to 10 seconds during STA connect
//   - Do NOT call isEspNowAvailable() from this function —
//     isEspNowOK is not yet set until setupESPNOW() runs
//==============================================================================
void setupWiFi() {
  // Step 1a: Enable AP temporarily to capture MAC address
  WiFi.mode(WIFI_AP);
  vTaskDelay(pdMS_TO_TICKS(100));
  // Step 1b: Clean slate - disconnect and cycle WiFi off/on
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  vTaskDelay(pdMS_TO_TICKS(200));

  // Step 1c: Start Access Point on fixed channel 6
  WiFi.mode(WIFI_AP);
  WiFi.softAP(
      config.apSSID.c_str(),
      config.apPass.c_str(),
      ESPNOW_WIFI_CHANNEL,                         // Channel 6 - fixed
      0                                            // SSID visible
  );
  
  lockEspNowChannel();                             // Lock radio to channel 6
  DEBUG_PRINTLN("[SETUP WIFI] AP started on channel 6");
  ipString = WiFi.softAPIP().toString();
  DEBUG_PRINTF("[SETUP WIFI] AP IP: %s\n", ipString);

  // Step 1d: Reset flags - ESP-NOW status determined later
  //          after setupESPNOW() and isEspNowAvailable()
  staFailedFlag = false;
  channelMismatchFlag = false;

  // Step 2: Optional STA mode for internet connectivity
  if (config.wifiMode == "STA") {
    DEBUG_PRINTLN("[SETUP WIFI] Enabling STA...");
    WiFi.mode(WIFI_AP_STA);                        // Dual mode: AP + STA
    WiFi.begin(config.staSSID.c_str(), config.staPass.c_str());

    // Wait up to 10 seconds for STA connection (25 × 400ms)
    int retries = 0;
    while (WiFi.status() != WL_CONNECTED && retries < 25) {
      vTaskDelay(pdMS_TO_TICKS(400));
      retries++;
    }

    if (WiFi.status() == WL_CONNECTED) {
      ipString = WiFi.localIP().toString();
      DEBUG_PRINTLN("[SETUP WIFI] STA Connected");
      DEBUG_PRINTF("[SETUP WIFI] STA IP: %s\n", ipString);
      staFailedFlag =false;
      lockEspNowChannel();                         // Re-lock after mode change

      // Verify router channel matches ESP-NOW channel
      // channelMismatchFlag stored here, evaluated later
      // by isEspNowAvailable() after setupESPNOW()
      if (WiFi.channel() != ESPNOW_WIFI_CHANNEL) {
        channelMismatchFlag = true;
        DEBUG_PRINTF("[SETUP WIFI] CHANNEL MISMATCH: Router=%d ESP-NOW=%d\n",
                     WiFi.channel(), ESPNOW_WIFI_CHANNEL);
      }
    } else {
      // STA failed - revert to AP only mode
      DEBUG_PRINTLN("[SETUP WIFI] STA failed – staying AP only");
      staFailedFlag = true;
      esp_wifi_disconnect();
      esp_wifi_set_mode(WIFI_MODE_AP);
      lockEspNowChannel();                         // Re-lock after mode change
    }
  }
}
//---14=========================================================================

//+++15=========================================================================
//==============================================================================
// wifiWatchdogTask
//==============================================================================
// Purpose:
//   FreeRTOS task that continuously monitors WiFi connectivity, internet access,
//   and channel configuration. Automatically reconnects on disconnection,
//   synchronizes time via NTP, and maintains ESP-NOW channel compatibility.
//   Acts as the system's network health manager.
//
// Task Properties:
//   Type: Infinite loop FreeRTOS task
//   Priority: 2 (higher than LED, equal to button)
//   Stack: 4096 bytes (larger for network operations)
//   Core: 0 (core 0, separate from LED/button tasks)
//   Parameter: pvParameter (unused, required by FreeRTOS)
//
// Primary Responsibilities:
//   1. Monitor WiFi channel compatibility with ESP-NOW
//   2. Detect STA disconnections and reconnect
//   3. Verify internet connectivity (not just WiFi)
//   4. Synchronize time from NTP servers periodically
//   5. Update global status flags for web interface
//
// Monitoring Intervals:
//   Channel Check:     Every loop iteration (10s in STA, 5s in AP)
//   STA Reconnect:     Exponential backoff (2s → 60s max)
//   Internet Check:    Every 30 seconds
//   NTP Sync:          Every 6 hours (21600000ms) or on-demand
//
// Channel Monitoring Logic:
//   Problem:
//   - Router may change channels automatically
//   - Channel-hopping WiFi can break ESP-NOW
//   - Must detect and flag incompatibility
//   
//   Detection:
//   - Read current WiFi channel every loop
//   - Compare with ESPNOW_WIFI_CHANNEL (6)
//   - If mismatch: set channelMismatchFlag, disable isEspNowActive directly
//   - If match: clear channelMismatchFlag, call isEspNowAvailable()
//     to re-evaluate ESP-NOW status based on isEspNowOK and channelMismatchFlag
//   
//   Recovery:
//   - Automatic if router returns to channel 6
//   - isEspNowAvailable() re-checks isEspNowOK AND channelMismatchFlag
//   - ESP-NOW re-enabled only if both conditions met
//
// Reconnection Strategy:
//   Exponential Backoff Algorithm:
//   - Start:  2 seconds delay
//   - Growth: Double after each failure
//   - Max:    60 seconds delay
//   - Reset:  Back to 2s on success
//   
//   Why Exponential Backoff:
//   - Reduces network spam during extended outages
//   - Quick reconnection for brief disconnects
//   - Prevents overwhelming router during boot storms
//   - Standard practice for network reliability
//
// Reconnection Sequence (When STA Disconnected):
//   1. Set globalInternetStatus = false
//   2. Flash SOS pattern (visual alert)
//   3. Switch to AP-only mode (disable STA)
//   4. Lock ESP-NOW channel
//   5. Set ntpDue flag (time may drift)
//   6. Wait backoff delay (2s, 4s, 8s... up to 60s)
//   7. Increase backoff delay for next failure
//   8. Switch back to AP+STA mode
//   9. Attempt WiFi.begin() connection
//   10. Wait up to 10 seconds for connection
//   11. If success: Reset delay to 2s, lock channel
//   12. If failure: Loop back, backoff already increased
//
// Internet Connectivity Check:
//   Method: TCP connection to 8.8.8.8:53 (Google DNS)
//   
//   Why Google DNS:
//   - Highly reliable (99.99% uptime)
//   - Fast response (<50ms typically)
//   - Port 53 (DNS) rarely blocked
//   - No HTTP parsing needed
//   
//   Timeout: 2500ms (2.5 seconds)
//   
//   Success:
//   - TCP connection established
//   - Set globalInternetStatus = true
//   - MQTT/NTP can proceed
//   
//   Failure:
//   - Connection timeout
//   - Set globalInternetStatus = false
//   - WiFi connected but no internet gateway
//   - Could be ISP outage or router issue
//
// NTP Time Synchronization:
//   Triggers:
//   - ntpDue flag set (initial boot or after disconnect)
//   - 6 hours elapsed since last sync (21600000ms)
//   
//   Process:
//   1. Call getLocalTime() with 10s timeout
//   2. Verify year >= 2025 (sanity check)
//   3. Call syncNtpToRtc() to update RTC hardware
//   4. Record current time in lastSyncTime string
//   5. Reset ntpDue flag
//   6. Update lastNtpSync timestamp
//   
//   Why 6-Hour Interval:
//   - RTC drift typically <1 second per day
//   - 6 hours ensures <0.25s drift
//   - Reduces NTP server load
//   - Sufficient accuracy for scheduling
//   
//   Sanity Check (year >= 2025):
//   - Prevents accepting bogus time
//   - ESP32 boots with time = 1970 before NTP
//   - Only accept realistic timestamps
//   - Protects against NTP server errors
//
// AP-Only Mode Handling:
//   If config.wifiMode == "AP":
//   - Lock ESP-NOW channel (prevent drift)
//   - Skip all STA reconnection logic
//   - Skip internet checks (no STA = no internet)
//   - Skip NTP sync (no internet connection)
//   - Delay 5 seconds and continue loop
//   - Minimal CPU usage in standalone mode
//
// Global Variables Read:
//   config.wifiMode:         AP or STA mode setting
//   isEspNowOK:              ESP-NOW init status (from setupESPNOW)
//   ESPNOW_WIFI_CHANNEL:     Required channel (6)
//
// Global Variables Modified:
//   channelMismatchFlag:     Set/cleared based on channel check
//   isEspNowActive:          Directly set false on mismatch,
//                             re-evaluated via isEspNowAvailable() on match
//   globalInternetStatus:    True internet connectivity
//   ntpDue:                  NTP sync needed
//   lastSyncTime:            Last NTP sync time string
//
// Local State Variables:
//   currentWiFiDelay:
//   - Exponential backoff delay (2s → 60s)
//   - Doubles on each failure
//   - Resets to 2s on success
//   
//   lastInternetCheck:
//   - Timestamp of last connectivity check
//   - 30-second interval enforcement
//   
//   lastNtpSync:
//   - Timestamp of last NTP synchronization
//   - 6-hour interval enforcement
//   
//   ntpDue (local):
//   - Local sync-needed flag
//   - Set true on boot and after STA disconnect
//   - Cleared after successful NTP sync
//
// Why Core 0:
//   - Network operations can block
//   - Isolate from time-critical LED/button tasks
//   - WiFi driver typically runs on core 0
//   - Better separation of concerns
//
// Relationship with Other Functions:
//   setupWiFi()          → initial channel and STA setup
//   setupESPNOW()        → sets isEspNowOK
//   isEspNowAvailable()  → combines isEspNowOK + channelMismatchFlag
//   lockEspNowChannel()  → prevents channel drift
//   syncNtpToRtc()       → updates RTC from NTP
//
// Network Failure Scenarios:
//   1. Router Power Loss:
//      - STA disconnects immediately
//      - Watchdog switches to AP-only
//      - Auto-reconnects when router returns
//   
//   2. WiFi Interference:
//      - Intermittent disconnections
//      - Backoff prevents reconnection storms
//      - Stabilizes after interference clears
//   
//   3. ISP Outage:
//      - WiFi connected, internet check fails
//      - globalInternetStatus = false
//      - MQTT shows disconnected
//      - Web interface still accessible via AP
//   
//   4. Router Channel Change:
//      - Channel mismatch detected
//      - isEspNowActive set false directly
//      - Auto-recovers if router returns to channel 6
//
// NTP Server Configuration:
//   Configured in setup():
//   - configTime(0, 0, "pool.ntp.org")
//   - Uses NTP pool (round-robin servers)
//   - Timezone applied separately (applyTimezone)
//   - Fallback to RTC if NTP unavailable
//
// Internet Check vs WiFi Check:
//   WiFi.status() == WL_CONNECTED:
//   - Connected to WiFi router
//   - IP address assigned
//   - Can access local network
//   - Does NOT guarantee internet
//   
//   client.connect("8.8.8.8", 53):
//   - Can reach internet servers
//   - Router has working gateway
//   - ISP connection functional
//   - True end-to-end connectivity
//
// Timing Accuracy:
//   millis() Overflow:
//   - Overflows every ~49 days
//   - Interval checks handle overflow correctly
//   - (millis() - timestamp) arithmetic wraps properly
//   - No special handling needed
//
// Error Recovery Philosophy:
//   Automatic Recovery:
//   - WiFi disconnects → auto-reconnect
//   - Channel restored → auto-re-enable ESP-NOW
//   - Internet returns → auto-resume MQTT
//   
//   Manual Recovery Required:
//   - Wrong credentials → user must update config
//   - Router offline long-term → user intervention
//
// Power Consumption:
//   Active Monitoring:
//   - WiFi radio: ~80mA continuous
//   - Internet check: +20mA for 2.5s
//   - NTP sync: +30mA for ~5s
//   - Task overhead: <1mA
//   
//   Sleep Periods:
//   - vTaskDelay blocks task (no CPU)
//   - WiFi remains active (can't sleep)
//   - Overall: ~100mA average in STA mode
//
// Common Issues:
//   "STA LOST" Loop:
//   - Wrong WiFi password
//   - Router MAC filtering enabled
//   - Router at capacity (max clients)
//   - Weak signal (too far from router)
//   
//   "Internet Lost (WiFi OK)":
//   - ISP outage
//   - Router no gateway configured
//   - Firewall blocking outbound TCP
//   - DNS server down
//   
//   "CHANNEL MISMATCH":
//   - Router auto-selected different channel
//   - Interference caused router to switch
//   - DFS (Dynamic Frequency Selection) active
//   - Must lock router to channel 6
//
// Integration with Other Components:
//   mqttTask:
//   - Checks globalInternetStatus before connecting
//   - Reconnects when status returns true
//   
//   schedulerTask:
//   - Uses synchronized time from NTP
//   - Falls back to RTC if NTP unavailable
//   
//   Web Interface:
//   - Displays channelMismatchFlag warnings
//   - Shows lastSyncTime in status page
//   - Indicates internet connectivity
//
// Safety Notes:
//   - Task never exits (infinite loop)
//   - Network calls can block for seconds
//   - Stack size 4096 bytes (check for overflow)
//   - Exponential backoff prevents network abuse
//   - Always maintains AP mode (device accessible)
//
// Post-Conditions (Every Loop):
//   - channelMismatchFlag reflects current channel state
//   - isEspNowActive updated via isEspNowAvailable() on match
//   - globalInternetStatus reflects actual connectivity
//   - NTP sync attempted if due or overdue
//   - LED pulsed to show task alive
//   - Reconnection attempted if STA down
//
// Notes:
//   - Runs on core 0 (opposite LED/button on core 1)
//   - 10-second main loop in STA mode
//   - 5-second loop in AP-only mode
//   - Critical for system network resilience
//   - Most complex task due to multiple responsibilities
//==============================================================================
void wifiWatchdogTask(void *pvParameter) {
    const int INITIAL_RECONNECT_DELAY = 2000;
    const int MAX_RECONNECT_DELAY     = 60000;
    static int currentWiFiDelay       = INITIAL_RECONNECT_DELAY;

    unsigned long lastInternetCheck = 0;
    unsigned long lastNtpSync       = 0;

    bool ntpDue = true;        // Force NTP sync at boot
    bool rtcNeedsSync = true;  // RTC must be synced after NTP

      DEBUG_PRINTLN("[WIFI WATCHDOG] Task started.");
    for (;;) {
        int wifiStatus = WiFi.status();
        // ---------------------------------------------------------
        // 0. RTC → ESP fallback (runs even without WiFi)
        // ---------------------------------------------------------
        if (!isClockSynced && isRTCavailable) {
            DateTime rt = rtc.now();
            if (rt.year() >= 2025) {
                syncEspFromRtc();
                DEBUG_PRINTLN("[WATCHDOG] System time restored from RTC (no WiFi).");
            }
        }

        // ---------------------------------------------------------
        // 1. Channel Monitoring
        // ---------------------------------------------------------
        if (wifiStatus == WL_CONNECTED) {
            ipString = WiFi.localIP().toString();
            int currentWifiChannel = WiFi.channel();

            if (currentWifiChannel != ESPNOW_WIFI_CHANNEL) {
                channelMismatchFlag = true;
                isEspNowActive      = false;
            } else {
                channelMismatchFlag = false;
            }
        }

        // ---------------------------------------------------------
        // 2. Pure AP Mode
        // ---------------------------------------------------------
        if (config.wifiMode == "AP") {
            ipString = WiFi.softAPIP().toString();
            lockEspNowChannel();
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        // ---------------------------------------------------------
        // 3. STA Connectivity & Failover Logic
        // ---------------------------------------------------------
        if (wifiStatus != WL_CONNECTED) {
            DEBUG_PRINTLN("[WIFI WATCHDOG] STA LOST → entering failover/retry");
            globalInternetStatus = false;
            ntpDue = true;
            rtcNeedsSync = true;

            WiFi.disconnect();
            vTaskDelay(pdMS_TO_TICKS(100));

            DEBUG_PRINTF("[WIFI WATCHDOG] Attempting WiFi.begin. Backoff: %dms\n", currentWiFiDelay);

            esp_wifi_set_mode(WIFI_MODE_APSTA);
            updateEspNowInterface();

            WiFi.begin(config.staSSID.c_str(), config.staPass.c_str());

            unsigned long startAttempt = millis();
            while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 10000) {
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            if (WiFi.status() == WL_CONNECTED) {
                DEBUG_PRINTLN("[WIFI WATCHDOG] STA RESTORED");

                currentWiFiDelay = INITIAL_RECONNECT_DELAY;
                updateEspNowInterface();
                lockEspNowChannel();
                staFailedFlag = false;

                sntp_restart();
                ntpDue = true;
                lastNtpSync = 0;
            } 
            else {
                DEBUG_PRINTLN("[WIFI WATCHDOG] Connection failed. Backing off...");
                esp_wifi_set_mode(WIFI_MODE_AP);
                updateEspNowInterface();
                lockEspNowChannel();

                vTaskDelay(pdMS_TO_TICKS(currentWiFiDelay));

                if (currentWiFiDelay < MAX_RECONNECT_DELAY) {
                    currentWiFiDelay *= 2;
                    if (currentWiFiDelay > MAX_RECONNECT_DELAY)
                        currentWiFiDelay = MAX_RECONNECT_DELAY;
                }
            }

            continue;
        }

        // ---------------------------------------------------------
        // 4. Internet Health Check
        // ---------------------------------------------------------
        if (wifiStatus == WL_CONNECTED) {

            if (millis() - lastInternetCheck > 30000 || lastInternetCheck == 0) {
                lastInternetCheck = millis();

                WiFiClient client;
                client.setTimeout(2500);

                if (client.connect("8.8.8.8", 53)) {
                    if (!globalInternetStatus)
                        DEBUG_PRINTLN("[WIFI WATCHDOG] Internet Access Verified.");

                    globalInternetStatus = true;
                    client.stop();
                } 
                else {
                    if (globalInternetStatus)
                        DEBUG_PRINTLN("[WIFI WATCHDOG] Internet Lost (WiFi OK).");

                    globalInternetStatus = false;
                }
            }

            // ---------------------------------------------------------
            // 4b. RTC → ESP fallback if system time is invalid
            // ---------------------------------------------------------
            if (!isClockSynced) {
                if (isRTCavailable) {
                    DateTime rt = rtc.now();
                    if (rt.year() >= 2025) {
                        syncEspFromRtc();
                        DEBUG_PRINTLN("[WATCHDOG] System time restored from RTC.");
                    }
                }
            }

            // ---------------------------------------------------------
            // 5. NTP Synchronization
            // ---------------------------------------------------------
            if (ntpDue || (millis() - lastNtpSync > 21600000UL)) {

                // If RTC exists on this board, NTP sync must wait for it
                if (isRTCpresent && !isRTCavailable) {
                    DEBUG_PRINTLN("[WIFI WATCHDOG] RTC temporarily unavailable → delaying NTP sync");
                    continue;
                }

                // Wait for Internet
                if (!globalInternetStatus) {
                   // DEBUG_PRINTLN("[WIFI WATCHDOG] Internet down → delaying NTP sync");
                    continue;
                }

                struct tm timeinfo;

                if (getLocalTime(&timeinfo, 5000)) {

                    applyTimezone();
                    tzset();

                    if (timeinfo.tm_year + 1900 >= 2025) {

                        isClockSynced = true;

                        syncNtpToRtc();

                        rtcNeedsSync = false;
                        ntpDue = false;
                        lastNtpSync = millis();

                        char buf[20];
                        sprintf(buf, "%02d:%02d:%02d",
                                timeinfo.tm_hour,
                                timeinfo.tm_min,
                                timeinfo.tm_sec);

                        lastSyncTime = String(buf);
                        DEBUG_PRINTF("[WIFI WATCHDOG] NTP sync OK: %s\n", lastSyncTime.c_str());
                    }
                }
                else {
                    DEBUG_PRINTLN("[WIFI WATCHDOG] NTP not ready → retrying later");
                    globalInternetStatus = false;
                }
            }
        }

        gpio_set_level(STATUS_LED, 0);
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}


//---15=========================================================================
//+++16=========================================================================
// rtcTemperatureTask
//==============================================================================
// Purpose:
//   FreeRTOS task that periodically reads the DS3231 temperature sensor
//   and publishes the result via MQTT. Reports valid temperature readings
//   or "NAN" if the RTC is unavailable.
//
// Task Properties:
//   Type:      Infinite loop FreeRTOS task
//   Interval:  60000ms (1 minute)
//   Parameter: parameter (unused, required by FreeRTOS)
//
// Behavior:
//   Each iteration:
//   1. Call getRTCTemperature() to update rtcTemperature and isRTCavailable
//   2. Format message ID from MSGTMP constant as hex string (e.g., "F9")
//   3. If RTC available and temperature is valid (not NAN):
//      - Format temperature as 2-decimal string
//      - Build MQTT payload via createMQTTPayload()
//      - Publish via publishMQTTState()
//   4. If RTC unavailable or temperature is NAN:
//      - Build MQTT payload with "NAN" as value
//      - Publish via publishMQTTState()
//   5. Sleep 60 seconds before next reading
//
// MQTT Payload:
//   Message ID:  MSGTMP (hex, e.g., "F9")
//   Unit index:  0 (not unit-specific)
//   Value:       Temperature as "XX.XX" string, or "NAN" on failure
//   Source:      config.mdnsName (device identifier)
//
// Use Case:
//   - Continuous temperature monitoring and reporting
//   - Remote temperature visibility via MQTT broker
//   - RTC health indication (NAN payload signals hardware issue)
//
// Called By:
//   - Created as FreeRTOS task in setup()
//
// Global Variables Read:
//   rtcTemperature (float):   Updated by getRTCTemperature()
//   isRTCavailable (bool):    Updated by getRTCTemperature()
//   config.mdnsName (String): Device identifier for MQTT payload
//
// Related Functions:
//   - getRTCTemperature()    - Performs I2C read and updates globals
//   - createMQTTPayload()    - Formats payload for MQTT transmission
//   - publishMQTTState()     - Transmits payload to broker
//
// Post-Conditions:
//   - MQTT broker receives temperature update every 60 seconds
//   - "NAN" published if RTC hardware is unavailable
//
// Notes:
//   - Parameter unused (required by FreeRTOS signature)
//   - Both isRTCavailable and isnan() checked before publishing valid data
//   - Temperature formatted to 2 decimal places
//   - 60-second interval balances freshness with DS3231 update rate
//     (sensor updates internally every 64 seconds)
//==============================================================================
void rtcTemperatureTask(void *parameter) {
    for (;;) {
        getRTCTemperature();   // updates rtcTemperature and isRTCavailable
        if (isRTCavailable && !isnan(rtcTemperature)) {
            String tempStr = String(rtcTemperature, 2);
            createMQTTPayload(MSGTMP, 0, tempStr, config.mdnsName);
            publishMQTTState();
            DEBUG_PRINTF("[RTC TEMP] %.2f °C\n", rtcTemperature);
        }
        else {
            createMQTTPayload(MSGTMP, 0, "NAN", config.mdnsName);
            publishMQTTState();
            DEBUG_PRINTLN("[RTC TEMP] RTC not available");
        }

        vTaskDelay(pdMS_TO_TICKS(60000)); // 1 minute
    }
}
//---16=========================================================================
//+++17=========================================================================
// isValidFQDN
//==============================================================================
// Purpose:
//   Validate whether a string is a properly formatted Fully Qualified
//   Domain Name (FQDN). Used to validate MQTT broker DNS input before
//   storing to NVS.
//
// Parameters:
//   dns (const String&) - Domain name string to validate
//
// Returns:
//   true  - Valid FQDN format or empty string
//   false - Fails any validation rule below
//
// Validation Rules (applied in order):
//   1. Empty string       → valid (field is optional)
//   2. Length > 253       → invalid (RFC 1035 maximum)
//   3. No dot present     → invalid (must be fully qualified)
//   4. Invalid characters → invalid (only a-z, A-Z, 0-9, '-', '.' allowed)
//   5. Ends with '-'      → invalid (trailing hyphen not allowed)
//   6. Ends with '.'      → invalid (trailing dot not allowed)
//   7. Per-label checks   → each label (text between dots) must:
//      - Not be empty
//      - Not start with '-'
//      - Not end with '-'
//
// Usage Examples:
//   isValidFQDN("broker.hivemq.com")  → true
//   isValidFQDN("my-mqtt.local")      → true
//   isValidFQDN("")                   → true  (empty = optional)
//   isValidFQDN("-invalid.com")       → false (label starts with hyphen)
//   isValidFQDN("bad-.label.com")     → false (label ends with hyphen)
//   isValidFQDN("nodot")              → false (missing dot)
//   isValidFQDN("trailing.")          → false (trailing dot)
//
// Called By:
//   - Web interface input validation before saving MQTT DNS to NVS
//
// Notes:
//   - RFC 1035 also specifies max label length of 63 characters
//     per label — this is not enforced here
//   - Uppercase letters accepted (DNS is case-insensitive)
//   - Underscore (_) not permitted — some real-world hostnames
//     use underscores but these are technically non-RFC-compliant
//========================================================================
bool isValidFQDN(const String& dns) {
    if (dns.length() == 0) return true;
    if (dns.length() > 253) return false;
    if (dns.indexOf('.') == -1) return false;
    for (int i = 0; i < dns.length(); i++) {
        char c = dns.charAt(i);
        if (!(isalnum(c) || c == '-' || c == '.')) return false;
    }
    if (dns.endsWith("-")) return false;
    if (dns.endsWith(".")) return false;
    int start = 0; 
    while (start < dns.length()) {
        int dot = dns.indexOf('.', start);
        int end = (dot == -1) ? dns.length() : dot;
        int len = end - start;
        if (len == 0) return false;
        if (dns.charAt(start) == '-') return false;
        if (dns.charAt(end - 1) == '-') return false;
        start = (dot == -1) ? dns.length() : dot + 1;
    }
    return true;
}
//---17==========================================================================
//+++18=========================================================================
// isValidIP
//==============================================================================
// Purpose:
//   Validate whether a string has valid IPv4 address format. Used to
//   validate MQTT broker IP input before storing to NVS.
//
// Parameters:
//   str (String) - IP address string to validate
//
// Returns:
//   true  - String has valid IPv4 format (exactly 3 dots, digits only)
//   false - Fails any validation rule below
//
// Validation Rules:
//   - Must contain exactly 3 dots (implies 4 octets)
//   - All non-dot characters must be digits (0-9)
//   - Empty string → false (0 dots, fails dot count)
//   - Does NOT validate octet ranges (999.999.999.999 passes)
//   - Does NOT validate empty octets (1..2.3 passes)
//   - Does NOT validate leading zeros
//
// Usage Examples:
//   isValidIP("192.168.1.1")      → true
//   isValidIP("10.0.0.1")         → true
//   isValidIP("999.999.999.999")  → true  (format valid, values not checked)
//   isValidIP("192.168.1")        → false (only 2 dots)
//   isValidIP("192.168.a.1")      → false (contains letter)
//   isValidIP("")                 → false (no dots)
//
// Called By:
//   - Web interface input validation before saving MQTT IP to NVS
//
// Notes:
//   - Lightweight format check only — not a full semantic validator
//   - For range validation, use IPAddress.fromString() instead
//   - Unlike isValidFQDN(), empty string returns false here
//==============================================================================
bool isValidIP(String str) {
    int dots = 0; 
    for (int i = 0; i < str.length(); i++) {
        if (str[i] == '.') {
            dots++;
        }
        else if (!isdigit(str[i])) {
            return false; 
        }
    }
    return dots == 3;
}
//---18=========================================================================

//==============================================================================
//                         ESP-NOW SETUP
//==============================================================================
//+++19=========================================================================
// setupESPNOW
//==============================================================================
// Purpose:
//   Initialize ESP-NOW protocol and register broadcast peer for master-to-slave
//   and slave-to-master communication. Sets isEspNowOK flag to reflect the
//   outcome, which is later checked by isEspNowAvailable().
//
// Parameters: None
// Returns:    void
//
// ESP-NOW Overview:
//   Connectionless peer-to-peer protocol developed by Espressif.
//   Enables direct communication between ESP32 devices without requiring
//   a WiFi router connection. Used here for all master/slave messaging
//   including unit control, status updates, and registration.
//
// Configuration Steps:
//   1. Initialize ESP-NOW protocol stack
//      - On failure: set isEspNowOK = false, return immediately
//   2. Build peer struct (memset to zero for stability):
//      - Address: broadcastAddress (FF:FF:FF:FF:FF:FF)
//      - Channel: ESPNOW_WIFI_CHANNEL (6)
//      - Encryption: disabled
//      - Interface: WIFI_IF_AP if config.wifiMode == "AP" or "AP_STA",
//                   WIFI_IF_STA otherwise
//   3. Remove existing peer if already registered (clean re-registration)
//   4. Register broadcast peer via esp_now_add_peer()
//      - On failure: set isEspNowOK = false, return immediately
//   5. Register receive callback (onEspNowRecv)
//   6. Set isEspNowOK = true (only reached if all steps succeed)
//
// Interface Selection:
//   Uses config.wifiMode string (not live WiFi mode query):
//   - config.wifiMode == "AP" or "AP_STA" → WIFI_IF_AP
//   - Any other value                     → WIFI_IF_STA
//
// Critical Behavior:
//   - esp_now_init() failure: sets isEspNowOK = false, returns immediately
//     (no restart — system continues without ESP-NOW)
//   - esp_now_add_peer() failure: sets isEspNowOK = false, returns immediately
//   - isEspNowOK flag is the key output of this function
//   - isEspNowAvailable() should be called AFTER this function to
//     determine final ESP-NOW status (combines isEspNowOK with
//     channelMismatchFlag set during setupWiFi())
//
// Broadcast Peer:
//   - Address: FF:FF:FF:FF:FF:FF (all slaves receive)
//   - Single transmission reaches all registered slaves
//   - No individual peer registration needed per slave
//   - Unencrypted (required for broadcast compatibility)
//
// Channel Requirement:
//   - Must match ESPNOW_WIFI_CHANNEL (6)
//   - Must match all slave devices
//   - Must match router channel if STA mode active
//   - Channel mismatch detected in setupWiFi() sets channelMismatchFlag
//
// Dependencies:
//   - setupWiFi() must run first (WiFi on channel 6)
//   - broadcastAddress[] must be set to FF:FF:FF:FF:FF:FF
//   - onEspNowRecv() callback must be defined
//   - channelMismatchFlag may already be set by setupWiFi()
//
// Global Variables Modified:
//   isEspNowOK: true if all init steps succeed, false on any failure
//
// Called By:
//   - setup() - after setupWiFi(), before isEspNowAvailable()
//
// Interaction with isEspNowAvailable():
//   isEspNowAvailable() checks BOTH:
//   - isEspNowOK (set by this function)
//   - channelMismatchFlag (set by setupWiFi())
//   Both must be favorable for ESP-NOW to be active.
//
// Failure Scenarios:
//   esp_now_init() fails:
//   - isEspNowOK = false
//   - Function returns immediately
//   - Likely hardware or memory issue
//
//   esp_now_add_peer() fails:
//   - isEspNowOK = false
//   - Function returns immediately
//   - System continues without ESP-NOW
//   - AP mode still functional, slave control disabled
//
// Debug Output:
//   "[SETUP ESPNOW] init failed."        - esp_now_init() failure
//   "[SETUP ESPNOW] Failed to add peer"  - esp_now_add_peer() failure
//
// Notes:
//   - Called once during setup, ESP-NOW active for device lifetime
//   - Commented-out debug block (steps 4) logs MAC/interface details
//   - Encryption disabled is mandatory for broadcast mode
//   - Do not call isEspNowAvailable() until after this function completes
//==============================================================================
void setupESPNOW() {
  // 1. Initialize Stack
  if (esp_now_init() != ESP_OK) {
      isEspNowOK = false; 
      DEBUG_PRINTLN(F("[SETUP ESPNOW] init failed.")); 
      return; 
  }

  // 2. Prepare Peer Struct (Using memset for stability)
  esp_now_peer_info_t peerInfo;
  memset(&peerInfo, 0, sizeof(peerInfo)); 
  memcpy(peerInfo.peer_addr, broadcastAddress, 6);  

  // 3. Interface Selection
  // If config is AP or Dual Mode, use AP interface for broadcasting.
  if (config.wifiMode == "AP" || config.wifiMode == "AP_STA") {
      peerInfo.ifidx = WIFI_IF_AP;
  } else {
      peerInfo.ifidx = WIFI_IF_STA;
  }

  peerInfo.channel = ESPNOW_WIFI_CHANNEL; 
  peerInfo.encrypt = false;               

/*  // 4. Debug: Confirming the "Envelope" MAC vs the "Avatar" ID
  uint8_t currentMac[6];
  esp_read_mac(currentMac, (peerInfo.ifidx == WIFI_IF_AP) ? ESP_MAC_WIFI_SOFTAP : ESP_MAC_WIFI_STA);
  
  DEBUG_PRINTF("[ESPNOW] Radio Interface: %s\n", (peerInfo.ifidx == WIFI_IF_AP ? "AP" : "STA"));
  DEBUG_PRINTF("[ESPNOW] HW MAC (Envelope): %02X:%02X:%02X:%02X:%02X:%02X\n", 
               currentMac[0], currentMac[1], currentMac[2], currentMac[3], currentMac[4], currentMac[5]);
  DEBUG_PRINTF("[ESPNOW] MasterID (Inside): %s\n", masterID);
*/
  // 5. Peer Registration
  if (esp_now_is_peer_exist(broadcastAddress)) {
      esp_now_del_peer(broadcastAddress);
  }

  if (esp_now_add_peer(&peerInfo) != ESP_OK) {
      DEBUG_PRINTLN(F("[SETUP ESPNOW] Failed to add peer"));
      isEspNowOK = false;
      return; 
  }

  // 6. Finalize
  esp_now_register_recv_cb((esp_now_recv_cb_t)onEspNowRecv);
  isEspNowOK = true;
}
//---19=========================================================================
//+++20=========================================================================
// onEspNowRecv
//==============================================================================
// Purpose:
//   ESP-NOW receive callback invoked automatically by the ESP-NOW stack
//   whenever a wireless message arrives from any peer. Handles two distinct
//   message types: master command intercepts and slave status/registration
//   updates.
//
// Parameters:
//   info (const esp_now_recv_info*) - Sender MAC, RSSI, and receive metadata
//   data (const uint8_t*)           - Pointer to received data buffer
//   len  (int)                      - Length of received data in bytes
//
// Returns: void
//
// Packet Validation:
//   - Rejects any packet whose length does not exactly match
//     sizeof(masterData) or sizeof(updateMsg)
//   - Prevents buffer overflow from malformed packets
//
// Message Type 1: Master Command Intercept (len == sizeof masterData)
//   Detects and registers other master controllers seen on the network.
//   
//   Self-filter:
//   - Ignores messages where cmdMac == masterData.masterID (own messages)
//   
//   Registration Priority (first matching slot wins):
//   1. Slot where masters[i].mac == cmdMac (already known — update status)
//   2. Slot where masters[i].mac == "Unknown" (empty slot — register new)
//   3. Slot where masters[i].state == "?" (uncontacted — overwrite)
//   4. No slot found → set masterRegistryFull = true
//   
//   On successful slot match:
//   - Call setMasterMac() to persist MAC to NVS
//   - Call updateMasterStatus() to set state "Alive" in RAM
//   - Set masterRegistryFull = false
//
// Message Type 2: Slave Response Messages (len == sizeof updateMsg)
//   Validates slave MAC length (must be 12 characters) before processing.
//   
//   Routing flags:
//   - isForMe:       targetMaster == masterData.masterID
//   - isGlobalReset: targetMaster == "AAAAAAAAAAAA" (broadcast deregister)
//   
//   Message handlers:
//   MSGSTA  (0xFA): Status acknowledgment — always handled via
//                   handleStatusAcknowledge(); if isForMe and
//                   REG_WAITING → capturedSlaveMac set,
//                   currentRegResult = REG_SUCCESS_FA
//
//   MSGREG  (0xFB): Registration success — only if isForMe;
//                   handleRegistrationSuccess() called; if REG_WAITING →
//                   capturedSlaveMac set, currentRegResult = REG_SUCCESS_FB
//
//   MSGDREG (0xFC): Deregistration — only if isForMe or isGlobalReset;
//                   handleDeregistrationSuccess() called; if REG_WAITING →
//                   capturedSlaveMac set, currentRegResult = REG_SUCCESS_FC
//
//   MSGNOK  (0xFD): Registration failure (slave memory full) — only if
//                   isForMe; handleRegistrationFailure() called;
//                   if REG_WAITING → currentRegResult = REG_IDLE
//
//   MSGBAT  (0xFE): Battery warning — NOT filtered by isForMe,
//                   always handled via handleBatteryLow()
//
//   default:        Unknown message type logged and ignored
//
// Registration State Machine:
//   Integrates with web-based registration flow via currentRegResult:
//   REG_WAITING → REG_SUCCESS_FA  (MSGSTA received while waiting)
//   REG_WAITING → REG_SUCCESS_FB  (MSGREG or MSGDREG received while waiting)
//   REG_WAITING → REG_IDLE        (MSGNOK received while waiting)
//
// Global Variables Modified:
//   masterRegistryFull (bool):  true if no slot available, false if slot found
//   currentRegResult:           Registration flow state (see state machine)
//   capturedSlaveMac (String):  MAC of last slave involved in registration
//   updateMsg (struct):         Overwritten with incoming slave message data
//   masters[].mac, .state:      Updated via setMasterMac/updateMasterStatus
//
// Dependencies:
//   - handleStatusAcknowledge()      - Processes unit state updates
//   - handleRegistrationSuccess()    - Pairs new slave units
//   - handleDeregistrationSuccess()  - Unpairs slave units
//   - handleRegistrationFailure()    - Handles slave memory full condition
//   - handleBatteryLow()             - Processes battery warnings
//   - setMasterMac()                 - Persists master MAC to NVS
//   - updateMasterStatus()           - Updates master state in RAM
//
// Notes:
//   - Runs in ESP-NOW callback context — keep processing minimal
//   - Messages not addressed to this master are logged and ignored
//     (except MSGSTA which is always processed, and MSGBAT)
//   - Both sizeof checks must pass or packet is silently dropped
//==============================================================================
void onEspNowRecv(const esp_now_recv_info* info, const uint8_t* data, int len) {
    if (len != sizeof(updateMsg) && len != sizeof(masterData)) {
        DEBUG_PRINTLN("[ESPNOW RECEIVE] invalid packet size");
        return;                               
    } 
    if (len == sizeof(masterData)) {
        struct_message cmd;                   
        memcpy(&cmd, data, sizeof(cmd));      
        String cmdMac = String(cmd.masterID);
        if (cmdMac == masterData.masterID) return;
        DEBUG_PRINTF("[ESPNOW RECEIVE MASTER] Master ID: %s\n", cmdMac.c_str()); 
        int targetSlot = -1;                  
        for (int i = 0; i < maxMasters; i++) {
            if (masters[i].mac == cmdMac) {
                targetSlot = i;               
                DEBUG_PRINTF("[ESPNOW RECEIVE MASTER] Master already Recorded at slot: %d\n", i);
                updateMasterStatus(cmdMac, "Alive"); 
                break;                        
            }
        }
        if (targetSlot == -1) {               
            for (int i = 0; i < maxMasters; i++) {
                if (masters[i].mac == "Unknown") {
                    targetSlot = i;           
                    setMasterMac(masters[i].number, cmdMac);
                    updateMasterStatus(cmdMac, "Alive");
                    DEBUG_PRINTF("[ESPNOW RECEIVE MASTER] New Master Saved %s to Slot %d\n", cmdMac.c_str(), i);
                    break;                    
                }
            }
        }
        if (targetSlot == -1) {               
            for (int i = 0; i < maxMasters; i++) {
                if (masters[i].state == "?") {
                    targetSlot = i;           
                    setMasterMac(masters[i].number, cmdMac);
                    updateMasterStatus(cmdMac, "Alive");
                    DEBUG_PRINTF("[ESPNOW RECEIVE MASTER] New Master Saved %s replacing Slot %d\n", cmdMac.c_str(), i);
                    break;                    
                }
            }
        }
        if (targetSlot == -1) {               
            masterRegistryFull = true;        
            DEBUG_PRINTLN("[ESPNOW RECEIVE MASTER] Registry Full! No 'Unknown' or '?' slots available.");
        } else {
            masterRegistryFull = false;
        }
    }
    if (len == sizeof(updateMsg)) {
        memcpy(&updateMsg, data, sizeof(updateMsg));
        String rxSlaveMac = String(updateMsg.slaveMac);      
        String targetMaster = String(updateMsg.masterMac);   
        if (rxSlaveMac.length() != 12) {
            DEBUG_PRINTF("[ESPNOW RECEIVE UPDATE] Invalid slave MAC length: %d (expected 12)\n", rxSlaveMac.length());
            return;                           
        }
        bool isForMe = (targetMaster == masterData.masterID);
        bool isGlobalReset = (targetMaster == "AAAAAAAAAAAA");
        DEBUG_PRINTF ("[ESPNOW RECEIVE UPDATE] Update message : %s\n",getMessageTypeName(updateMsg.updateMsgId));
        switch (updateMsg.updateMsgId) {
            case MSGSTA:
                handleStatusAcknowledge(updateMsg, rxSlaveMac);
                if (currentRegResult == REG_WAITING && isForMe) {
                    capturedSlaveMac = rxSlaveMac;      
                    currentRegResult = REG_SUCCESS_FA;   
                }
                break;
            case MSGREG:
                if (isForMe) {
                    handleRegistrationSuccess(updateMsg, rxSlaveMac);
                    if (currentRegResult == REG_WAITING) {
                        capturedSlaveMac = rxSlaveMac; ;   
                        currentRegResult = REG_SUCCESS_FB; 
                    }
                } else {
                    DEBUG_PRINTF("[ESPNOW RECEIVE UPDATE] Ignored MSGREG not for me (target: %s)\n", targetMaster.c_str());
                }
                break;
            case MSGDREG:
                if (isForMe || isGlobalReset) {
                    handleDeregistrationSuccess(updateMsg, rxSlaveMac, targetMaster);
                    if (currentRegResult == REG_WAITING) {
                        capturedSlaveMac = rxSlaveMac;     
                        currentRegResult = REG_SUCCESS_FC;  
                    }
                } else {
                    DEBUG_PRINTF("[ESPNOW RECEIVE UPDATE] Ignored MSGDREG not for me (target: %s)\n", targetMaster.c_str());
                }
                break;
            case MSGNOK:
                if (isForMe) {
                    handleRegistrationFailure(updateMsg, rxSlaveMac);
                    if (currentRegResult == REG_WAITING) {
                        currentRegResult = REG_IDLE;      
                    }
                } else {
                    DEBUG_PRINTF("[ESPNOW RECEIVE UPDATE] Ignored MSGNOK not for me (target: %s)\n", targetMaster.c_str());
                }
                break;
            case MSGBAT:
                handleBatteryLow(updateMsg, targetMaster);
                break;
            default:
                DEBUG_PRINTF("[ESPNOW RECEIVE UPDATE] Unknown message type: 0x%02X from %s\n", 
                            updateMsg.updateMsgId, rxSlaveMac.c_str());
                break;
        }
    }
}
//---20=========================================================================
//+++21=========================================================================
// broadcastSlave
//==============================================================================
// Purpose:
//   Transmit a relay control command to slave units via ESP-NOW broadcast.
//   Supports both individual unit commands and group broadcasts. Implements
//   retry bursts, acknowledgment tracking, dead unit detection, and sequence
//   number management for replay attack prevention.
//
// Parameters:
//   unit    (byte) - Target unit number (1-16 for unit mode, ignored if isGroup)
//   state   (bool) - Desired relay state (true = ON, false = OFF)
//   isGroup (bool) - If true, sends a group broadcast (targetUnit forced to 0)
//
// Returns: void
//
// Operation:
//   1. Target Resolution:
//      - isGroup == true:  targetUnit = 0, idx = 0 (group slot)
//      - isGroup == false: targetUnit = unit, idx = unit
//
//   2. Failure Counter (individual units only, idx > 0):
//      - Increment units[idx].ack on each call
//      - When ack reaches ackFailMax: mark unit state as "DEAD",
//        send MSGNOK update, publish MQTT state
//      - Group commands (isGroup = true) bypass ack tracking entirely
//
//   3. Packet Preparation:
//      - masterData.unit        = targetUnit (0 for group, 1-16 for unit)
//      - masterData.buttonState = state
//      - masterData.group       = isGroup
//      - masterData.dimValue    = 0 (reserved, always 0)
//
//   4. Burst Transmission (sendBroadCntr iterations):
//      - Increment seqNum before each burst
//      - Scramble via fnv1a64_scramble(seqNum) for replay protection
//      - Send via esp_now_send() to broadcast address (FF:FF:FF:FF:FF:FF)
//      - Delay sendBroadDelay ms between bursts
//
//   5. Sequence Number Persistence:
//      - Increment messagesSinceSave counter
//      - Call saveSeqNum() every saveInterval messages to persist to NVS
//
// Command Structure (masterData):
//   masterID:      12-character hex MAC address of this master controller
//   unit:          Target unit (0 = group, 1-16 = specific unit)
//   buttonState:   Desired relay state (true = ON, false = OFF)
//   group:         Group broadcast flag (mirrors isGroup parameter)
//   dimValue:      Dimming level (always 0, reserved for future use)
//   scrambledSeq:  FNV-1a hash of seqNum + MAC for replay protection
//
// Dead Unit Detection:
//   - Unit marked "DEAD" after ackFailMax consecutive failed transmissions
//   - MQTT state published and MSGNOK broadcast on transition to DEAD
//   - Recovery: ack counter reset to 0 when slave sends status acknowledgment
//   - NOTE: Unlike previous versions, DEAD units are NOT skipped —
//     commands are still transmitted regardless of DEAD state
//
// Sequence Number Management:
//   - seqNum incremented once per iteration (sendBroadCntr times per call)
//   - Saved to NVS every saveInterval messages to survive power loss
//   - Scrambled with FNV-1a hash combining seqNum + master MAC
//
// Called By:
//   - handleMasters()      - web interface control handlers
//   - checkAllSchedules()  - scheduler for automated on/off events
//   - Registration/deregistration workflows
//
// Dependencies:
//   - ESP-NOW initialized and active
//   - fnv1a64_scramble() - generates scrambled sequence number
//   - saveSeqNum()       - persists sequence number to NVS
//   - onEspNowRecv()     - processes slave acknowledgment responses
//==============================================================================
void broadcastSlave(byte unit, bool state, bool isGroup) {
    // 1. Determine actual ID and Array Index
    // If isGroup is true, we force the ID to 0. Otherwise, we use the unit ID provided.
    byte targetUnit = isGroup ? 0 : unit;
    int idx = targetUnit; 

    // 2. Failure Counter Logic (Skip for Group 0)
    // We only track ACKs/DEAD status for individual units (1-16)
    if (!isGroup && idx > 0 && units[idx].ack < ackFailMax) {
        units[idx].ack++;
        if (units[idx].ack == ackFailMax) {
            units[idx].state = "DEAD"; 
            updateMsg.updateMsgId = MSGNOK;
            #ifdef DEBUG
                DEBUG_PRINTF("[BROADCAST] ALERT: Unit %d fail limit reached. Status -> DEAD\n", targetUnit);
            #endif

            createMQTTPayload(updateMsg.updateMsgId, targetUnit, "DEAD");
            publishMQTTState();
        }
    }

    // 3. Prepare the ESP-NOW data packet
    masterData.unit        = targetUnit; // Always 0 if isGroup is true
    masterData.buttonState = state;
    masterData.group       = isGroup;
    masterData.dimValue    = 0;
    
    esp_err_t result = ESP_OK;

    // 4. Send the command burst
    for (int i = 0; i < sendBroadCntr; i++) {
        seqNum++;
        masterData.scrambledSeq = fnv1a64_scramble(seqNum);
        result = esp_now_send(broadcastAddress, 
                             (uint8_t*)&masterData, 
                             sizeof(masterData));                            
        
        vTaskDelay(pdMS_TO_TICKS(sendBroadDelay));
    }

    // 5. Sequence Number Persistence
    messagesSinceSave++;
    if (messagesSinceSave >= saveInterval) {
        saveSeqNum();
        messagesSinceSave = 0;
    }

#ifdef DEBUG
    if (result == ESP_OK) {
        DEBUG_PRINTF("[BROADCAST SLAVE] %s (ID %d) -> %s | Bursts: %d\n",
                     isGroup ? "GROUP" : "UNIT",
                     targetUnit, 
                     state ? "ON" : "OFF",      
                     sendBroadCntr);            
    } else {
        DEBUG_PRINTF("[BROADCAST SLAVE] Error: %s\n", esp_err_to_name(result));
    }
#endif
}
//---21=========================================================================
//+++22=========================================================================
// setUnitMac
//==============================================================================
// Purpose:
//   Update a unit's MAC address in both RAM and NVS persistent storage.
//   Authoritative method for assigning or clearing unit MAC addresses,
//   ensuring persistence across reboots.
//
// Parameters:
//   unitId (int)          - Unit number (1-16, 1-based)
//   mac    (const String&) - MAC address string or "Unknown" to clear
//
// Returns: void (silent return on invalid unitId)
//
// Operation:
//   1. Validate unitId is within range (1 to maxUnits) — return if invalid
//   2. Update units[unitId - 1].mac in RAM (0-based index)
//   3. Open NVS "units" namespace in read-write mode
//   4. Construct key as "uMac" + unitId (e.g., "uMac1", "uMac12")
//   5. Persist MAC address string to NVS
//   6. Close NVS namespace
//
// Key Format:
//   - 1-based unit numbering in NVS keys for human readability
//   - Examples: "uMac1", "uMac2", ... "uMac16"
//   - Matches web interface unit numbering convention
//
// MAC Address Format:
//   - Expected: 12-character uppercase hex string (e.g., "A1B2C3D4E5F6")
//   - Special value "Unknown" indicates unregistered/cleared unit
//   - No format validation performed — caller responsible for correctness
//
// Usage Contexts:
//   - Registration:   setUnitMac(unitId, "A1B2C3D4E5F6")
//                     called by handleRegistrationSuccess()
//   - Deregistration: setUnitMac(unitId, "Unknown")
//                     called by handleDeregistrationSuccess()
//   - Web UI update:  setUnitMac(unitId, capturedMac)
//                     called by handleUpdateReg()
//
// Thread Safety:
//   - Not thread-safe — should only be called from main loop or web handlers
//   - NVS operations are synchronous and blocking
//
// Related Functions:
//   - setMasterMac()                  - Equivalent for master controller registry
//   - loadNVS()                       - Loads MAC addresses from NVS to RAM on startup
//   - handleRegistrationSuccess()     - Primary caller during pairing
//   - handleDeregistrationSuccess()   - Primary caller during unpairing
//==============================================================================
void setUnitMac(int unitId, const String& mac) {
    if (unitId < 1 || unitId > maxUnits) {
        return;
    }
    units[unitId].mac = mac;
    prefs.begin("units", false); 
    String key = "uMac" + String(unitId); 
    prefs.putString(key.c_str(), mac);
    prefs.end();
}
//---22=======================================================================
//+++23=========================================================================
// setMasterMac
//==============================================================================
// Purpose:
//   Update a master controller's MAC address in both RAM and NVS persistent
//   storage. Authoritative method for assigning master MAC addresses,
//   ensuring persistence across reboots.
//
// Parameters:
//   masterId (int)           - Master controller index (0-based, 0 to maxMasters-1)
//   mac      (const String&) - MAC address string to assign
//
// Returns: void (silent return on invalid masterId)
//
// Operation:
//   1. Validate masterId is within range (0 to maxMasters-1) — return if invalid
//   2. Update masters[masterId].mac in RAM (direct 0-based index, no offset)
//   3. Open NVS "masters" namespace in read-write mode
//   4. Construct key as "mMac" + masterId (e.g., "mMac0", "mMac4")
//   5. Persist MAC address string to NVS
//   6. Close NVS namespace
//
// Key Format:
//   - 0-based master numbering in NVS keys
//   - Examples: "mMac0", "mMac1", ... "mMac4"
//   - RAM index and NVS key index are identical (no offset)
//
// MAC Address Format:
//   - Expected: 12-character uppercase hex string (e.g., "A1B2C3D4E5F6")
//   - No format validation performed — caller responsible for correctness
//
// Usage Contexts:
//   - New master detected:    setMasterMac(slot, cmdMac)
//                             called by onEspNowRecv() on master intercept
//   - Unknown slot overwrite: setMasterMac(slot, cmdMac)
//                             called by onEspNowRecv() when state == "?"
//
// Thread Safety:
//   - Not thread-safe — should only be called from ESP-NOW callback or
//     web handlers
//   - NVS operations are synchronous and blocking
//
// Related Functions:
//   - setUnitMac()         - Equivalent for slave unit registry
//   - loadNVS()            - Loads MAC addresses from NVS to RAM on startup
//   - updateMasterStatus() - Updates master state in RAM (companion function)
//   - onEspNowRecv()       - Primary caller during master detection
//==============================================================================
void setMasterMac(int masterId, const String& mac) {

    if (masterId < 0 || masterId >= maxMasters) {
        return;
    }

    // Update RAM using the exact same index as the Key
    masters[masterId].mac = mac;
    prefs.begin("masters", false); 
    String key = "mMac" + String(masterId); 
    prefs.putString(key.c_str(), mac);
    prefs.end();

    DEBUG_PRINTF("[NVS] Saved Master %d MAC: %s\n", masterId, mac.c_str());
}
//---23=========================================================================
//+++24=========================================================================
// handleStatusAcknowledge
//==============================================================================
// Purpose:
//   Process status acknowledgment messages (MSGSTA / 0xFA) received from
//   slave units via ESP-NOW. Updates unit state in RAM and publishes
//   status to MQTT broker.
//
// Parameters:
//   updateMsg  (const espnow_update_message&) - ESP-NOW message containing
//                                               slave state info
//   rxSlaveMac (String) - MAC address of the responding slave (12 chars)
//
// Returns: void
//
// Operation:
//   1. Extract new state string ("ON" / "OFF") from updateMsg.slaveState
//   2. Log received MAC, unit ID, and new state to serial debug output
//   3. Search units[] array from index 1 to maxUnits-1 (index 0 skipped):
//      - Match condition: units[i].mac is non-empty AND
//        case-insensitive match with rxSlaveMac
//      - On match:
//          * Reset units[i].ack to 0 (clears failure counter)
//          * If state has changed:
//              - Update units[i].state to new state
//              - Call createMQTTPayload(updateMsg.updateMsgId, i, newState)
//              - Call publishMQTTState()
//              - Log state change to serial
//          * If state unchanged: update units[i].state silently (no MQTT)
//          * Set unitFound = true
//          * NOTE: no break — continues scanning all slots (multiple
//            units may share same MAC)
//   4. If any unit was found (unitFound == true):
//      - Update units[0].state to newState (Group slot mirrors last state)
//
// Side Effects:
//   - Resets unit acknowledgment failure counter to 0 for matched units
//   - Updates units[i].state in RAM for all matching units
//   - Updates units[0].state (Group slot) if any unit matched
//   - Publishes MQTT status update only when state actually changes
//
// Called By:
//   - onEspNowRecv() - on every MSGSTA message received
//
// Notes:
//   - State is not persisted to NVS — volatile RAM only
//   - No action taken if rxSlaveMac not found in units[] array
//   - units[] loop starts at index 1 — Group slot (index 0) never matched
//     directly but updated as a mirror at the end if any unit matched
//   - MAC comparison is case-insensitive (equalsIgnoreCase)
//   - MQTT publish only triggered on actual state change, not on
//     duplicate acknowledgments with same state
//   - groupMembers[] array is not consulted in this version
//   - No DEAD unit recovery detection in this version
//==============================================================================
void handleStatusAcknowledge(const espnow_update_message &updateMsg, String rxSlaveMac) {
    String newState = updateMsg.slaveState ? "ON" : "OFF";
    bool unitFound = false;

    // A single, concise entry point log
    DEBUG_PRINTF(">> ESP-NOW RX [%s] ID:%d State:%s\n", rxSlaveMac.c_str(), updateMsg.unitNumber, newState.c_str());

    for (int i = 1; i < maxUnits; i++) {
        if (units[i].mac != "" && units[i].mac.equalsIgnoreCase(rxSlaveMac)) {
            units[i].ack = 0;

            if (units[i].state != newState) {
                units[i].state = newState;
                
                createMQTTPayload(updateMsg.updateMsgId, i, newState);
                publishMQTTState();
                
                // Only log the actual state change to keep Serial quiet
                DEBUG_PRINTF("   [MQTT] Unit %d Updated: %s\n", i, newState.c_str());
            } else {
                units[i].state = newState;
            }
            unitFound = true;
        }
    }

    if (unitFound) {
        units[0].state = newState; 
    }
}
//---24=========================================================================
//+++25=========================================================================
// handleRegistrationSuccess
//==============================================================================
// Purpose:
//   Process successful registration messages (MSGREG / 0xFB) received from
//   slave units during the pairing process. Completes master-slave binding
//   by storing the slave's MAC address and initializing its state.
//   Handles two distinct registration paths: group membership (unit 0)
//   and standard unit registration (units 1-16).
//
// Parameters:
//   updateMsg  (const espnow_update_message&) - ESP-NOW message containing
//                                               unitNumber and slaveState
//   rxSlaveMac (String) - MAC address of the newly registered slave (12 chars)
//
// Returns: void
//
// Operation:
//   1. Extract unit ID from updateMsg.unitNumber (0-based)
//      - idx = unitId (no offset)
//   2. Validate unit ID is within range (0 to maxUnits-1) — log and return
//      if invalid
//   3. PATH A — Unit 0 (Group Membership):
//      - Search groupMembers[] for existing entry matching rxSlaveMac
//      - Search groupMembers[] for first empty slot (mac == "" or "Unknown")
//      - If MAC already registered: no action (duplicate ignored)
//      - If new MAC and empty slot found:
//          * Store rxSlaveMac in groupMembers[emptySlot].mac
//          * Adopt name from units[] if a matching MAC is found (units 1-16),
//            otherwise default to "Group Member <slot>"
//          * Persist to NVS: "gMac<slot>" and "gName<slot>" in "group_reg"
//          * Reset units[0].mac = "Unknown" and units[0].state = "?"
//   4. PATH B — Units 1-16 (Standard Registration):
//      - Call setUnitMac(unitId, rxSlaveMac) to persist MAC to NVS and RAM
//      - Set units[idx].state from updateMsg.slaveState ("ON" or "OFF")
//      - Reset units[idx].ack to 0 (fresh start for new registration)
//   5. Clear active pairing flag (activePairingIdx = -1) — both paths
//
// Side Effects:
//   PATH A (unit 0):
//   - Updates groupMembers[].mac and groupMembers[].name in RAM
//   - Persists group member MAC and name to "group_reg" NVS namespace
//   - Resets units[0].mac to "Unknown" and units[0].state to "?"
//   PATH B (units 1-16):
//   - Persists slave MAC to NVS via setUnitMac()
//   - Updates units[].mac and units[].state in RAM
//   - Resets units[].ack counter to 0
//   BOTH PATHS:
//   - Clears global activePairingIdx pairing state variable
//
// Called By:
//   - onEspNowRecv() - on MSGREG message received and isForMe is true
//
// Notes:
//   - Unit 0 is the Group slot — registration adds slave to groupMembers[]
//     rather than updating units[0] directly
//   - Group name adoption: slave name is inherited from units[] if the same
//     MAC is already registered as an individual unit
//   - If no empty group slot is available, the registration is silently
//     ignored (no MSGNOK sent, no error recovery)
//   - State is not persisted to NVS for unit path — volatile RAM only
//   - Invalid unit ID is logged but does not trigger any recovery action
//   - activePairingIdx reset happens regardless of which path was taken
//==============================================================================
void handleRegistrationSuccess(const espnow_update_message &updateMsg, String rxSlaveMac) {
    int unitId = updateMsg.unitNumber;  
    int idx = unitId;

    if (unitId < 0 || unitId >= maxUnits) {
        DEBUG_PRINTF("[REG ERROR] Invalid Unit ID: %d\n", unitId);
        return;  
    }

    if (unitId == 0) {
        // --- Handle Unit 0 Group Membership ONLY ---
        int existingSlot = -1;
        int emptySlot = -1;
        for (int i = 0; i < maxGroupMembers; i++) {
            if (groupMembers[i].mac == rxSlaveMac) { existingSlot = i; break; }
            if (emptySlot == -1 && (groupMembers[i].mac == "" || groupMembers[i].mac == "Unknown")) {
                emptySlot = i;
            }
        }

        if (existingSlot == -1 && emptySlot != -1) {
            groupMembers[emptySlot].mac = rxSlaveMac;
            
            String adoptedName = "Group Member " + String(emptySlot);
            for (int u = 1; u < maxUnits; u++) {
                if (units[u].mac == rxSlaveMac) {
                    adoptedName = units[u].name;
                    break;
                }
            }
            groupMembers[emptySlot].name = adoptedName;

            prefs.begin("group_reg", false);
            prefs.putString(("gMac" + String(emptySlot)).c_str(), groupMembers[emptySlot].mac);
            prefs.putString(("gName" + String(emptySlot)).c_str(), groupMembers[emptySlot].name);
            prefs.end();
            
            DEBUG_PRINTF("[REG SUCCESS] Slave %s added to Group Registry Slot %d\n", rxSlaveMac.c_str(), emptySlot);
            units[0].mac = "Unknown";
            units[0].state = "?"; 
        }
    } else {
        // --- Standard Unit 1-16 Logic ---
        DEBUG_PRINTF("[REG SUCCESS] Unit %d paired to %s\n", unitId, rxSlaveMac.c_str()); 
        setUnitMac(unitId, rxSlaveMac);  
        units[idx].state = updateMsg.slaveState ? "ON" : "OFF";  
        units[idx].ack = 0;
    }
    activePairingIdx = -1;  
}
//---25=========================================================================
//+++26=========================================================================
// handleDeregistrationSuccess
//==============================================================================
// Purpose:
//   Process successful deregistration messages (MSGDREG / 0xFC) from slave
//   units. Removes the slave binding from both the group registry and the
//   unit registry, wiping all associated schedule data from RAM and NVS.
//
// Parameters:
//   updateMsg  (const espnow_update_message&) - ESP-NOW deregistration message
//   rxSlaveMac (String) - MAC address of the slave being deregistered
//   target     (String) - Target master MAC; "AAAAAAAAAAAA" indicates a
//                         global reset (slave factory reset), otherwise
//                         identifies the specific master that requested
//                         deregistration
//
// Returns: void
//
// Operation:
//   1. Validate rxSlaveMac — return immediately if empty or "Unknown"
//   2. Determine isGlobalReset: true if target == "AAAAAAAAAAAA"
//
//   3. PATH A — Group Registry cleanup (group_reg namespace):
//      - Search all groupMembers[] slots for matching MAC
//      - For each match:
//          * Set groupMembers[i].mac  = "Unknown"
//          * Set groupMembers[i].name = "N.A."
//          * Persist cleared values to NVS: "gMac<i>", "gName<i>"
//          * Increment clearedCount
//
//   4. PATH B — Unit Registry cleanup (units 1 to maxUnits-1):
//      - Skip index 0 — Group slot intentionally excluded
//      - Two sub-cases based on isGlobalReset:
//
//      Case A — Global Reset (isGlobalReset == true):
//          * Clear ALL unit slots where units[i].mac == rxSlaveMac
//          * Used when slave has been factory reset and all bindings
//            must be removed regardless of which unit they belong to
//
//      Case B — Surgical Delete (isGlobalReset == false):
//          * Clear ONLY the slot at pendingUnitIdx if
//            units[pendingUnitIdx].mac == rxSlaveMac
//          * Used when web admin explicitly deregisters a specific unit
//
//      For each cleared slot (both cases):
//          * Call setUnitMac(i, "Unknown") to clear MAC in RAM and NVS
//          * Set units[i].state = "?" and units[i].ack = 0
//          * Open "schedule" NVS namespace
//          * For each day (0-6):
//              - For each event (0-3):
//                  * Clear scheduleRAM[i][d][e].minutes = -1
//                  * Clear scheduleRAM[i][d][e].turnOn  = false
//                  * Clear scheduleRAM[i][d][e].enabled = false
//              - Remove NVS key "u%d_d%d" (unit, day) if it exists
//          * Close "schedule" NVS namespace
//          * Increment clearedCount
//
//   5. Log total cleared record count if clearedCount > 0
//
// Side Effects:
//   - Clears groupMembers[].mac and groupMembers[].name in RAM and NVS
//   - Clears units[].mac to "Unknown" via setUnitMac() for matched units
//   - Resets units[].state to "?" and units[].ack to 0
//   - Wipes scheduleRAM[i][d][e] for all cleared unit slots
//     (minutes, turnOn, and enabled all reset)
//   - Removes schedule NVS keys matching "u%d_d%d" format for cleared units
//
// Called By:
//   - onEspNowRecv() - on MSGDREG when isForMe or isGlobalReset is true
//
// Notes:
//   - Global reset clears all slots matching rxSlaveMac (multiple matches
//     possible if same MAC registered under several unit numbers)
//   - Surgical delete targets only pendingUnitIdx — set by web handler
//     before broadcastSlave() is called
//   - NVS schedule keys use format "u%d_d%d" matching the format used
//     by loadNVS() — one key per unit/day combination
//   - scheduleRAM[i][d][e].enabled is explicitly reset to false to
//     prevent ghost triggers after deregistration
//==============================================================================
void handleDeregistrationSuccess(const espnow_update_message &updateMsg, String rxSlaveMac, String target) {
    if (rxSlaveMac == "Unknown" || rxSlaveMac == "") return;  

    int clearedCount = 0;
    bool isGlobalReset = (target == "AAAAAAAAAAAA");

    // 1. Group Registry Cleanup
    // If a slave clears the master, it should always be removed from the group list
    prefs.begin("group_reg", false);
    for (int g = 0; g < maxGroupMembers; g++) {
        if (groupMembers[g].mac == rxSlaveMac) {
            groupMembers[g].mac = "Unknown";
            groupMembers[g].name = "N.A.";
            prefs.putString(("gMac" + String(g)).c_str(), "Unknown");
            prefs.putString(("gName" + String(g)).c_str(), "N.A.");
            clearedCount++;
        }
    }
    prefs.end();

    // 2. PHYSICAL UNITS (1 to 16)
    for (int i = 1; i < maxUnits; i++) { 
        bool shouldClear = false;

        if (isGlobalReset) {
            // Case A: Slave was factory reset. Clear ALL units matching its MAC.
            if (units[i].mac == rxSlaveMac) shouldClear = true;
        } else {
            // Case B: Web Admin deleted a specific unit. Clear ONLY the targeted index.
            // i matches the slot we are currently deleting
            if (i == pendingUnitIdx && units[i].mac == rxSlaveMac) shouldClear = true;
        }

        if (shouldClear) {
            // --- Execute Wipe ---
            setUnitMac(i, "Unknown");  
            units[i].state = "?"; 
            units[i].ack = 0;

            prefs.begin("schedule", false);  
            for (int d = 0; d < 7; d++) {
                for (int e = 0; e < 4; e++) {
                    scheduleRAM[i][d][e].minutes = -1;
                    scheduleRAM[i][d][e].turnOn  = false;
                    scheduleRAM[i][d][e].enabled = false; 
                }
                // Match loadNVS key format "u%d_d%d"
                char key[16];
                sprintf(key, "u%d_d%d", i, d); 
                if (prefs.isKey(key)) prefs.remove(key);
            }
            prefs.end();  
            
            DEBUG_PRINTF("[UNIT DEREG] Unit %d purged (Mode: %s).\n", 
                         i, isGlobalReset ? "GLOBAL" : "SURGICAL");
            clearedCount++;
        }
    }

    if (clearedCount > 0) {
        DEBUG_PRINTF("[DEREG DONE] Cleaned %d entries for MAC: %s\n", clearedCount, rxSlaveMac.c_str());    
    }
}
//---26==========================================================================
//+++27==========================================================================
// handleRegistrationFailure
//===============================================================================
// Handles a failed registration response (MSGNOK) received from a slave
// unit that has no free unit slots available.
//
// Parameters:
//   updateMsg  (const espnow_update_message&) - ESP-NOW message containing
//                                               the rejected unitNumber
//   rxSlaveMac (String) - MAC address of the slave that rejected the request
//
// Returns: void
//
// Operation:
//   1. Log the failure — prints the slave MAC and the unit number that
//      could not be registered.
//   2. Set currentRegResult = REG_FAILURE_FD to signal a "full device"
//      failure to the registration state machine.
//   3. Reset activePairingIdx = -1 to clear the active pairing session.
//
// Called By:
//   - onEspNowRecv() - when MSGNOK is received during a registration attempt
//
// Notes:
//   - REG_FAILURE_FD indicates the slave is full (no free unit slots)
//   - Setting activePairingIdx = -1 cancels any ongoing pairing session
//   - No NVS writes or RAM changes beyond state flags
//===============================================================================
void handleRegistrationFailure(const espnow_update_message &updateMsg, String rxSlaveMac) {
    DEBUG_PRINTF("[REGISTRATION ALERT] Slave %s is FULL. Cannot register unit %d\n", 
                 rxSlaveMac.c_str(),        
                 updateMsg.unitNumber);     
    currentRegResult = REG_FAILURE_FD;  
    activePairingIdx = -1;  
}
//---27=========================================================================
//+++28=========================================================================
// handleBatteryLow
//==============================================================================
// Purpose:
//   Process low battery alert messages (MSGBAT / 0xFE) from remote master
//   controllers. Updates master status in RAM and publishes a critical
//   alert via MQTT for monitoring systems.
//
// Parameters:
//   updateMsg    (const espnow_update_message&) - ESP-NOW message containing
//                                                 battery alert
//   targetMaster (String) - MAC address of the master reporting low battery
//
// Returns: void
//
// Operation:
//   1. Log battery alert with master MAC
//   2. Call updateMasterStatus(targetMaster, "Battery") to update RAM
//   3. Search masters[] for matching MAC to resolve friendly name
//      - Found: use masters[i].name
//      - Not found: use "Unknown Master"
//   4. Format message ID as hex string from updateMsg.updateMsgId
//   5. Call createMQTTPayload(updateMsg.updateMsgId, 0, "Battery Low", masterName)
//   6. Call publishMQTTState() to transmit alert to broker
//
// Side Effects:
//   - Updates master status to "Battery Low" via updateMasterStatus()
//   - Publishes MQTT alert with "Battery Low" state value
//
// Called By:
//   - onEspNowRecv() - on MSGBAT message received (not filtered by isForMe)
//
// MQTT Payload:
//   Message ID: MSGBAT hex value
//   Unit ID:    0 (special identifier for master controller alerts,
//               distinguished from slave units 1-16)
//   Value:      "Battery Low"
//   Source:     Master's configured name or "Unknown Master"
//
// Notes:
//   - Only message type in onEspNowRecv() not filtered by isForMe —
//     battery alerts are always processed regardless of target
//   - masterName resolved at alert time from current masters[] RAM state
//   - Does not persist any changes to NVS
//==============================================================================
void handleBatteryLow(const espnow_update_message &updateMsg, String targetMaster) {
    DEBUG_PRINTF("[BATTERY ALERT] Master %s Battery is Low\n", 
                 targetMaster.c_str());  
    updateMasterStatus(targetMaster, "Battery Low");
    String masterName = "Unknown Master";  
    for (int i = 0; i < maxMasters; i++) {
        if (masters[i].mac == targetMaster) {
            masterName = masters[i].name;  
            break;  
        }
    }  
    createMQTTPayload(updateMsg.updateMsgId, 0, "Battery_Low", masterName);                 
    publishMQTTState();  
}
//---28==========================================================================
//+++29=========================================================================
// setupMQTT
//==============================================================================
// Purpose:
//   Initialize MQTT client configuration during system startup. Configures
//   broker connection parameters and keep-alive settings but does NOT
//   establish connection (deferred to mqttTask).
//
// Parameters: None
// Returns:    void
//
// Operation:
//   1. Validate prerequisites — return if either fails:
//      - WiFi must be in STA mode (config.wifiMode == "STA")
//      - At least one broker address configured (mqttDNS or mqttIP not empty)
//   2. Set broker server address via mqttClient.setServer():
//      - If config.mqttDNS not empty: use DNS hostname (priority)
//      - Else: use config.mqttIP
//      - Port: 1883 (standard MQTT)
//   3. Set keep-alive interval to 60 seconds via mqttClient.setKeepAlive()
//   4. Log configuration complete
//
// Configuration:
//   - Port:       1883 (standard MQTT, not encrypted)
//   - Keep-alive: 60 seconds
//   - Disconnect detection: ~90 seconds (1.5× keep-alive timeout)
//
// Prerequisites:
//   STA mode required:
//   - AP-only mode has no internet connectivity
//   - MQTT broker requires router connection
//   - System continues without MQTT if in AP mode
//
//   Broker address required:
//   - Either mqttDNS or mqttIP must be configured
//   - Both empty indicates MQTT intentionally disabled
//
// Side Effects:
//   - Configures mqttClient server address and keep-alive
//   - Does NOT establish connection or call mqttClient.connect()
//   - Logs detailed configuration status and next steps
//
// Called By:
//   - setup() - after WiFi initialization
//
// Notes:
//   - Actual connection attempts occur in mqttTask() via reconnectMQTT()
//   - DNS resolution deferred to connection time (not resolved here)
//   - System fully functional without MQTT — optional feature
//   - Debug output includes extensive user guidance for troubleshooting
//==============================================================================
void setupMQTT() {
  if (config.wifiMode != "STA") {
    DEBUG_PRINTLN("[SETUP MQTT] ⚠️  WiFi in AP mode, MQTT disabled");
    DEBUG_PRINTLN("[SETUP MQTT] MQTT requires Station (STA) mode for broker connectivity");
    DEBUG_PRINTLN("[SETUP MQTT] Switch to STA mode via web interface to enable MQTT");
    DEBUG_PRINTLN("[SETUP MQTT] Status updates will be available via web interface only");
    return;  
  }
  if (config.mqttDNS.isEmpty() && config.mqttIP.isEmpty()) {
    DEBUG_PRINTLN("[SETUP MQTT] No broker configured, MQTT disabled");
    DEBUG_PRINTLN("[SETUP MQTT] Configure broker via web interface to enable MQTT publishing");
    DEBUG_PRINTLN("[SETUP MQTT] System will continue operating without MQTT integration");
    return;  
  }
  if (!config.mqttDNS.isEmpty()) {
    mqttClient.setServer(config.mqttDNS.c_str(), 1883);
    DEBUG_PRINTF("[SETUP MQTT] ✓ Using DNS broker: %s:1883\n", config.mqttDNS.c_str());
    DEBUG_PRINTLN("[SETUP MQTT] DNS resolution will occur during connection attempt");
  } else {
    mqttClient.setServer(config.mqttIP.c_str(), 1883);
    DEBUG_PRINTF("[SETUP MQTT] ✓ Using IP broker: %s:1883\n", config.mqttIP.c_str());
    DEBUG_PRINTLN("[SETUP MQTT] Direct IP connection (no DNS resolution)");
  }
  mqttClient.setKeepAlive(60);
  DEBUG_PRINTLN("[SETUP MQTT] ✓ Keep-alive interval: 60 seconds");
  DEBUG_PRINTLN("[SETUP MQTT] Broker will detect disconnection within 90 seconds");  
  DEBUG_PRINTLN("[SETUP MQTT] ✓ Configuration complete");
  DEBUG_PRINTLN("[SETUP MQTT] Connection will be established in main loop");
  DEBUG_PRINTLN("[SETUP MQTT] Status updates will be published when slaves report state");
}
//---29==========================================================================
//+++30=========================================================================
// mqttTask
//==============================================================================
// Purpose:
//   FreeRTOS task running on Core 0 that manages MQTT broker connection
//   and message pump. Implements exponential backoff retry strategy for
//   connection failures and maintains persistent connection state.
//
// Task Properties:
//   Type:      Infinite loop FreeRTOS task
//   Core:      0 (network/communication core)
//   Parameter: pvParameters (unused, required by FreeRTOS)
//
// Operation:
//   Infinite loop with three validation stages:
//   
//   1. Configuration Check:
//      - If config.wifiMode != "STA": set mqttConnectedFlag = false,
//        sleep 10s, continue
//      - If config.mqttDNS and config.mqttIP both empty: set
//        mqttConnectedFlag = false, sleep 10s, continue
//   
//   2. WiFi Status Check:
//      - If WiFi.status() != WL_CONNECTED: set mqttConnectedFlag = false,
//        sleep 2s, continue
//   
//   3. MQTT Connection Management:
//      - If mqttClient.connected() is false:
//        - Call reconnectMQTT()
//        - If success:
//            - Set mqttConnectedFlag = true
//            - Reset retryInterval = 2000ms
//            - Log success
//        - If failure:
//            - Set mqttConnectedFlag = false
//            - Log failure and next retry delay
//            - Sleep retryInterval ms
//            - Double retryInterval (cap at maxInterval = 60000ms)
//            - Continue to next loop iteration
//      - Update mqttConnectedFlag = mqttClient.connected()
//      - Call mqttClient.loop() to pump message queue
//      - Sleep 100ms
//
// Retry Strategy:
//   - Initial retry:  2 seconds (2000ms)
//   - Exponential backoff: doubles on each failure
//   - Sequence: 2s → 4s → 8s → 16s → 32s → 60s (capped at maxInterval)
//   - Resets to 2s on successful connection
//
// Timing Constants:
//   retryInterval (static): 2000ms initial, doubles up to maxInterval
//   maxInterval:            60000ms (1 minute maximum retry delay)
//   Config/WiFi check:      10000ms / 2000ms sleep on failure
//   Message pump:           100ms sleep when connected
//
// Side Effects:
//   - Updates global mqttConnectedFlag (reflects connection state for web UI)
//   - Calls reconnectMQTT() which performs DNS resolution and connection
//   - Pumps MQTT message queue via mqttClient.loop()
//
// Global Variables Modified:
//   mqttConnectedFlag (bool):  true when connected, false otherwise
//   retryInterval (static int): doubles on failure, resets on success
//
// Called By:
//   - Created as FreeRTOS task in setup()
//
// Notes:
//   - Task never exits (infinite loop)
//   - Runs continuously on Core 0 (network core)
//   - mqttConnectedFlag provides real-time status to web interface
//   - Exponential backoff prevents overwhelming broker during outages
//==============================================================================
void mqttTask(void *pvParameters) {
    static int retryInterval = 2000;   
    const int maxInterval = 60000;     
    for (;;) {
        if (config.wifiMode != "STA" || (config.mqttDNS.isEmpty() && config.mqttIP.isEmpty())) {
            mqttConnectedFlag = false; 
            vTaskDelay(pdMS_TO_TICKS(10000)); 
            continue;
        }
        if (WiFi.status() != WL_CONNECTED) {
            mqttConnectedFlag = false; 
            vTaskDelay(pdMS_TO_TICKS(2000)); 
            continue;
        }
        if (!mqttClient.connected()) {
            if (reconnectMQTT()) {
                mqttConnectedFlag = true;
                retryInterval = 2000; 
                DEBUG_PRINTLN(F("[MQTT TASK] ✓ Connection established, starting message pump"));
            } else {
                mqttConnectedFlag = false;
                DEBUG_PRINTF("[MQTT TASK] ✗ Connection failed. Next retry in %d seconds.\n", retryInterval / 1000);
                vTaskDelay(pdMS_TO_TICKS(retryInterval));
                retryInterval = min(retryInterval * 2, maxInterval);
                continue; 
            }
        }
        mqttConnectedFlag = mqttClient.connected();
        mqttClient.loop();
        vTaskDelay(pdMS_TO_TICKS(100)); 
    }
}
//---30==========================================================================
//+++31=========================================================================
// reconnectMQTT
//==============================================================================
// Purpose:
//   Attempt to establish connection to MQTT broker with DNS/IP fallback
//   and detailed error diagnostics. Called by mqttTask when disconnected.
//
// Parameters: None
//
// Returns:
//   true  - Successfully connected to broker
//   false - Connection failed (see debug output for specific reason)
//
// Operation:
//   1. Prerequisites Validation:
//      - If config.wifiMode != "STA": log and return false
//      - If WiFi.status() != WL_CONNECTED: log status and return false
//   
//   2. Broker Address Resolution (two-stage fallback):
//      Stage 1: DNS/mDNS resolution (if config.mqttDNS not empty)
//        - Call WiFi.hostByName(config.mqttDNS, brokerIP)
//        - If successful: set resolved = true
//        - If failed: log failure, continue to Stage 2
//      
//      Stage 2: Static IP fallback (if config.mqttIP not empty)
//        - Call brokerIP.fromString(config.mqttIP)
//        - If successful: set resolved = true
//        - If failed: log invalid format
//      
//      If neither stage succeeds: log no reachable broker, return false
//   
//   3. Connection Attempt:
//      - Call mqttClient.setServer(brokerIP, 1883)
//      - Generate client ID: "<mdnsName>_<last6CharsOfMasterID>"
//      - Call mqttClient.connect(clientId, mqttUser, mqttPass)
//      - If success: log and return true
//      - If failure: decode error code, log specific reason, return false
//
// Client ID Format:
//   Pattern: "<config.mdnsName>_<last 6 chars of masterData.masterID>"
//   Example: "house_scheduler_A1B2C3"
//   Purpose: Prevents conflicts when multiple masters share broker
//
// Error Code Diagnostics:
//   -4: Timeout (broker unreachable on network)
//   -3: Connection lost (socket closed unexpectedly)
//   -2: Connect failed (socket error)
//    2: Bad client ID (rejected by broker)
//    4: Authentication failure (incorrect username/password)
//    5: Not authorized (valid credentials, insufficient permissions)
//   default: Unknown error (check broker logs)
//
// Called By:
//   - mqttTask() - when mqttClient.connected() returns false
//
// Side Effects:
//   - Calls mqttClient.setServer() with resolved broker IP
//   - Attempts mqttClient.connect() which may block briefly
//   - DNS resolution occurs on every call (handles dynamic IPs)
//
// Notes:
//   - Supports both FQDN/mDNS hostnames and direct IP addresses
//   - DNS resolution is not cached — performed fresh each call
//   - Port 1883 hardcoded (standard MQTT, unencrypted)
//   - Username/password required even if broker allows anonymous
//     (empty strings acceptable)
//==============================================================================
bool reconnectMQTT() {
  if (config.wifiMode != "STA") {
    DEBUG_PRINTLN(F("[RECONNECT MQTT] ⚠️ WiFi in AP mode, MQTT unavailable"));
    return false;
  }
  if (WiFi.status() != WL_CONNECTED) {
    DEBUG_PRINT(F("[RECONNECT MQTT] ⚠️ WiFi not connected, status="));
    DEBUG_PRINTLN(WiFi.status());
    return false;
  }
  IPAddress brokerIP;
  bool resolved = false;
  if (!config.mqttDNS.isEmpty()) {
    DEBUG_PRINTF("[RECONNECT MQTT] Sequence 1: Resolving Hostname '%s'...\n", config.mqttDNS.c_str());
    if (WiFi.hostByName(config.mqttDNS.c_str(), brokerIP)) {
      DEBUG_PRINTF("[RECONNECT MQTT] ✓ Resolved to IP: %s\n", brokerIP.toString().c_str());
      resolved = true;
    } else {
      DEBUG_PRINTLN(F("[RECONNECT MQTT] ✗ DNS/mDNS Resolution failed."));
    }
  }
  if (!resolved && !config.mqttIP.isEmpty()) {
    DEBUG_PRINTF("[RECONNECT MQTT] Sequence 2: Using configured IP '%s'...\n", config.mqttIP.c_str());
    if (brokerIP.fromString(config.mqttIP)) {
      resolved = true;
    } else {
      DEBUG_PRINTLN(F("[RECONNECT MQTT] ✗ Invalid IP format in config.mqttIP"));
    }
  }
  if (!resolved) {
    DEBUG_PRINTLN(F("[RECONNECT MQTT] ⚠️ No reachable broker address. Check Configuration."));
    return false;
  }
  mqttClient.setServer(brokerIP, 1883);
  String clientId = config.mdnsName;
  clientId += "_";
  clientId += String (masterData.masterID).substring(String (masterData.masterID).length() - 6);
  DEBUG_PRINTF("[RECONNECT MQTT] Client ID: %s\n", clientId.c_str());
  if (mqttClient.connect(clientId.c_str(), 
                         config.mqttUser.c_str(), 
                         config.mqttPass.c_str())) {
    DEBUG_PRINTLN(F("[RECONNECT MQTT] ✓ SUCCESS: Connected to broker."));
    return true; 
  } else {
    int state = mqttClient.state();
    DEBUG_PRINT(F("[RECONNECT MQTT] ✗ FAILED, rc="));
    DEBUG_PRINT(state);
    switch (state) {
      case -4: DEBUG_PRINTLN(F(" (Timeout: Broker unreachable)")); break;
      case -3: DEBUG_PRINTLN(F(" (Connection Lost)")); break;
      case -2: DEBUG_PRINTLN(F(" (Connect Failed: Socket error)")); break;
      case 2:  DEBUG_PRINTLN(F(" (Rejected: Bad Client ID)")); break;
      case 4:  DEBUG_PRINTF(" (Rejected: Bad Credentials for User '%s')\n", config.mqttUser.c_str()); break;
      case 5:  DEBUG_PRINTLN(F(" (Rejected: Not Authorized)")); break;
      default: DEBUG_PRINTLN(F(" (Check Broker Logs)")); break;
    }
    return false;
  }
}
//---31=========================================================================
//+++32=========================================================================
// createMQTTPayload
//==============================================================================
// Purpose:
//   Construct a comma-separated MQTT payload string containing unit state
//   information for publishing to the configured MQTT topic. Stores result
//   in global mqttGlobalPayload variable.
//
// Parameters:
//   msgId      (uint8_t)       - Message type identifier (e.g., MSGSTA, MSGBAT)
//   unitId     (int)           - Unit identifier (0 for group/master, 1-16 for slaves)
//   state      (const String&) - Current state ("ON", "OFF", "?", "DEAD", "Battery Low", etc.)
//   customName (const String&) - Custom name override for unitId=0 (group/master alerts)
//
// Returns: void
//
// Operation:
//   1. Validate unitId is within range (0 to maxUnits-1) — return if invalid
//
//   2. Determine unitName based on unitId:
//      - If unitId == 0 (group/master alert):
//          - Use customName if non-empty, else use units[0].name
//      - If unitId >= 1 (slave unit):
//          - Use units[unitId].name (direct 0-based index, no offset)
//
//   3. Build CSV-style payload string via String concatenation:
//      - from:      config.mdnsName (source controller hostname)
//      - msgId:     Message type name via getMessageTypeName(msgId)
//      - unitId:    Numeric unit identifier
//      - unitName:  Friendly name (resolved in step 2)
//      - unitState: Current operational state
//
//   4. Store result in global mqttGlobalPayload
//   5. Log completed payload
//
// Payload Format:
//   "from:<name>,msgId:<type>,unitId:<num>,unitName:<name>,unitState:<state>"
//
//   Example (slave unit):
//   "from:house_scheduler,msgId:Status,unitId:3,unitName:Bedroom Light,unitState:ON"
//
//   Example (master alert):
//   "from:house_scheduler,msgId:Battery,unitId:0,unitName:Controller 2,unitState:Battery Low"
//
// Special Cases:
//   - unitId=0: Group or master alert (uses customName if provided, else units[0].name)
//   - unitId=1-16: Slave unit (uses units[] array with direct index, no offset)
//   - Invalid unitId: Early return with error log (no payload created)
//
// Side Effects:
//   - Overwrites global mqttGlobalPayload string
//
// Called By:
//   - handleStatusAcknowledge() - slave status updates
//   - handleBatteryLow()        - master battery alerts
//==============================================================================
void createMQTTPayload(uint8_t msgId, int unitId, const String& state, const String& customName) 
{
    String unitName; 
    
    // Safety check for array bounds
    if (unitId < 0 || unitId >= maxUnits) {
        DEBUG_PRINTLN("[CREATE MQTT] Invalid unitId");
        return;
    }

    if (unitId == 0) {
        // Use custom name for Group/System messages if provided, else use units[0] name
        unitName = (customName.length() > 0) ? customName : units[0].name;
    } 
    else {
        // Direct mapping: unitId 1-16 corresponds to units[1-16]
        unitName = units[unitId].name;
    }

    mqttGlobalPayload  = "from:" + config.mdnsName;
    mqttGlobalPayload += ",msgId:" + String(getMessageTypeName(msgId));
    mqttGlobalPayload += ",moteID:" + String(unitId);
    mqttGlobalPayload += ",moteName:" + unitName;
    mqttGlobalPayload += ",Info:" + state;

    DEBUG_PRINTLN("[CREATE MQTT] Payload created: " + mqttGlobalPayload);
}
//---32=========================================================================
//+++33=========================================================================
// publishMQTTState
//==============================================================================
// Purpose:
//   Publish the prepared MQTT payload to the configured broker topic and
//   provide visual feedback via LED flash. Validates prerequisites before
//   attempting publish.
//
// Parameters: None (uses global mqttGlobalPayload)
// Returns:    void
//
// Operation:
//   1. Prerequisites Validation — return if any fails:
//      - config.wifiMode must be "STA" (not AP mode)
//      - mqttClient.connected() must be true
//      - mqttGlobalPayload must not be empty
//   
//   2. Publish Attempt:
//      - Call mqttClient.publish(config.mqttTopic, mqttGlobalPayload)
//      - Uses QoS 0 (fire-and-forget, no acknowledgment)
//      - Uses retain=false (default, messages not stored by broker)
//   
//   3. Success Handling:
//      - Set mqttFlash = true (triggers LED blink via ledTask)
//      - Clear mqttGlobalPayload = "" (prevents duplicate publish)
//      - Log success
//   
//   4. Failure Handling:
//      - Log error
//      - Retain mqttGlobalPayload (not cleared on failure)
//
// Side Effects:
//   - Clears mqttGlobalPayload on successful publish
//   - Sets mqttFlash flag (consumed by ledTask for 100ms visual indicator)
//   - Transmits data over network to MQTT broker
//
// Called By:
//   - handleStatusAcknowledge()   - after slave status updates
//   - handleBatteryLow()          - after master battery alerts
//   - broadcastSlave()            - after DEAD unit transitions
//   - rtcTemperatureTask()        - after temperature readings
//
// MQTT Settings:
//   - QoS:    0 (at most once delivery, no broker acknowledgment)
//   - Retain: false (messages not stored by broker for late subscribers)
//   - Topic:  config.mqttTopic (configured via web interface or NVS)
//
// Notes:
//   - Must be called after createMQTTPayload()
//   - Payload is NOT automatically retried on failure — caller must
//     recreate and republish if retry is desired
//   - mqttFlash provides quick visual confirmation of successful transmission
//==============================================================================
void publishMQTTState() {
  if (config.wifiMode != "STA" || !mqttClient.connected()) {
    DEBUG_PRINTLN(F("[PUBLISH MQTT] Publish skipped: Not connected"));
    return;                               
  }
  if (mqttGlobalPayload == "") {
    DEBUG_PRINTLN(F("[PUBLISH MQTT] Publish skipped: Payload is empty"));
    return;                               
  }
  if (mqttClient.publish(config.mqttTopic.c_str(), mqttGlobalPayload.c_str())) {
    DEBUG_PRINTLN(F("[PUBLISH MQTT] Publish Successful"));
    mqttFlash = true;
    mqttGlobalPayload = "";
  } else {
    DEBUG_PRINTLN(F("[PUBLISH MQTT] Publish Failed"));
  }
}
//---33==========================================================================
//+++34=========================================================================
// setMasterName
//==============================================================================
// Purpose:
//   Update the friendly name for a specific master controller in both RAM
//   and NVS persistent storage. Skips write if name is unchanged to reduce
//   NVS wear.
//
// Parameters:
//   masterId (int)           - Master controller index (0-based, 0 to maxMasters-1)
//   name     (const String&) - New friendly name string to assign
//
// Returns: void (silent return on invalid masterId or duplicate name)
//
// Operation:
//   1. Validate masterId is within range (0 to maxMasters-1) — return if invalid
//   2. Check if masters[masterId].name already equals name — return if same
//   3. Update masters[masterId].name in RAM (direct 0-based index, no offset)
//   4. Open NVS "masters" namespace in read-write mode
//   5. Construct key as "mName" + masterId (e.g., "mName0", "mName4")
//   6. Persist name string to NVS
//   7. Close NVS namespace
//
// Key Format:
//   - 0-based master numbering in NVS keys
//   - Examples: "mName0", "mName1", ... "mName4"
//   - RAM index and NVS key index are identical (no offset)
//
// NVS Optimization:
//   - Early return on duplicate name prevents unnecessary flash writes
//   - Extends NVS lifetime (typical flash endurance: ~100,000 cycles)
//   - Important for frequently updated fields like names
//
// Side Effects:
//   - Updates masters[].name in RAM
//   - Writes to NVS "masters" namespace if name changed
//   - Changes reflected in web interface immediately
//
// Called By:
//   - handleSaveMasters() - when user updates master controller names
//     via web interface
//
// Related Functions:
//   - setUnitName()   - Equivalent for slave unit friendly names
//   - setMasterMac()  - Updates master MAC address
//   - loadNVS()       - Loads master names from NVS to RAM on startup
//
// Notes:
//   - 0-based indexing used for both masterId parameter and array access
//   - No format validation performed — caller responsible for name content
//==============================================================================
void setMasterName(int masterId, const String& name) {
    // Corrected guard: Allow 0, but block anything >= maxMasters (5)
    if (masterId < 0 || masterId >= maxMasters) {
        return;
    }

    // Since masterId is now the index (0-4), we remove the "- 1"
    if (masters[masterId].name == name) {
        return; 
    }

    // Update RAM at the direct index
    masters[masterId].name = name;

    // Persist to NVS using the exact same index
    prefs.begin("masters", false);
    String key = "mName" + String(masterId); 
    prefs.putString(key.c_str(), name);
    prefs.end();
}
//---34=========================================================================
//+++35=========================================================================
// resetAllMasters
//==============================================================================
// Purpose:
//   Clear all master controller registrations and reset registry to default
//   state. Used for bulk cleanup via web interface "Clear All Controllers"
//   button.
//
// Parameters: None
// Returns:    void
//
// Operation:
//   For each master slot (i = 0 to maxMasters - 1):
//   1. Get masters[i].number (0-based index)
//   2. Call setMasterMac(id, "Unknown") to clear MAC in RAM and NVS
//   3. Call setMasterName(id, "Controller " + String(id)) to reset name
//   4. Set masters[i].state = "?" (unknown state in RAM)
//   After loop:
//   5. Set masterRegistryFull = false (allow new registrations)
//
// Default Names:
//   - Pattern: "Controller <number>" (e.g., "Controller 0", "Controller 1")
//   - Consistent with initNVS() which also writes "Controller <number>"
//     during factory reset
//
// Side Effects:
//   - Clears all master MAC addresses to "Unknown" in RAM and NVS
//   - Resets all master names to "Controller <ID>" in RAM and NVS
//   - Updates all master states to "?" in RAM (not persisted to NVS)
//   - Clears masterRegistryFull flag after loop completes
//   - Performs 10 NVS writes total (5 MACs + 5 names via setMaster* calls)
//
// Use Cases:
//   - Bulk decommissioning of all remote master controllers
//   - System reset before redeployment
//   - Clearing stale/invalid master entries
//
// Called By:
//   - handleMastersManager() - via AJAX when user confirms
//     "Clear All Masters" action in web interface
//
// Notes:
//   - Does NOT affect slave unit registrations (units[] array unchanged)
//   - Does NOT restart system or clear schedules
//==============================================================================
void resetAllMasters() {
    DEBUG_PRINTLN("[RESET MASTERS] Resetting all Master controllers...");
    for (int i = 0; i < maxMasters; i++) {
        int id = masters[i].number;
        setMasterMac(id, "Unknown");
        setMasterName(id, "Controller " + String(id));
        masters[i].state = "?";
    }
    masterRegistryFull = false;
    DEBUG_PRINTLN("[RESET MASTERS] All Master slots cleared.");
}
//---35=========================================================================
//+++36=========================================================================
// updateMasterStatus
//==============================================================================
// Purpose:
//   Update the operational status of a master controller identified by MAC
//   address. Used to track master health and battery state in real-time.
//
// Parameters:
//   mac      (String) - MAC address of the master controller (12 hex chars)
//   newState (String) - New status string ("Alive", "Battery Low", "?", etc.)
//
// Returns: void (silent no-op if MAC not found in registry)
//
// Operation:
//   1. Search masters[] array for entry matching mac
//   2. On match:
//      - Update masters[i].state = newState
//      - Log status change
//      - Return immediately (early exit after first match)
//   3. If no match found: silent return (no error logged)
//
// Common States:
//   "Alive"   - Master recently transmitted, functioning normally
//   "Battery Low" - Master reported low battery condition (MSGBAT)
//   "?"       - Unknown/disconnected state (default after boot)
//
// Side Effects:
//   - Updates masters[].state in RAM only (not persisted to NVS)
//   - Changes reflected immediately in web interface status display
//
// Called By:
//   - onEspNowRecv()      - sets "Alive" when master command intercepted
//   - handleBatteryLow()  - sets "Battery Low" on MSGBAT message received
//   - resetAllMasters()   - sets "?" when clearing registry
//
// Notes:
//   - State is volatile (RAM-only) — resets to "?" on system reboot
//   - No validation of newState content — caller responsible for valid values
//   - Silent failure if MAC not found — no error indication
//==============================================================================
void updateMasterStatus(String mac, String newState) {
    for (int i = 0; i < maxMasters; i++) {
        if (masters[i].mac == mac) {
            masters[i].state = newState;
            DEBUG_PRINTF("[UPDATE MASTERS] Master %s is now %s\n", 
                        mac.c_str(), 
                        newState.c_str());
            return; 
        }
    }
}
//---36=========================================================================
//+++37=========================================================================
// schedulerTask
//==============================================================================
// Purpose:
//   FreeRTOS task running on Core 1 that executes the automation scheduler.
//   Periodically checks all unit schedules and triggers relay state changes
//   based on configured time-of-day events.
//
// Parameters:
//   pvParameters - FreeRTOS task parameter (unused)
//
// Operation:
//   Infinite loop with health-gated execution:
//   1. System Health Check (via isSystemHealthy()):
//      - Validates RTC is operational
//      - Confirms system time is valid (year >= 2025)
//      - Verifies WiFi channel matches ESP-NOW requirements
//   2. If Healthy:
//      - Log current time (DEBUG builds only)
//      - Set isSchedulerRunning flag to true
//      - Call checkAllSchedules() to process time-based events
//   3. If Unhealthy:
//      - Set isSchedulerRunning flag to false
//      - Suspend schedule processing (safety measure)
//   4. Sleep for SCHEDULER_TICK interval (20 seconds)
//
// Execution Interval:
//   - SCHEDULER_TICK = 20000ms (20 seconds)
//   - Actual event resolution: 1 minute (via checkAllSchedules logic)
//
// Health Requirements:
//   - RTC must be initialized and responding
//   - System clock must be synchronized (valid year)
//   - WiFi channel must match ESP-NOW requirements (if applicable)
//
// Side Effects:
//   - Updates global isSchedulerRunning flag (for web UI display)
//   - Triggers relay commands via broadcastSlave() when events fire
//   - Updates unit states in units[] array
//
// Returns: Never returns (infinite task loop)
//
// Notes:
//   - Runs on Core 1 for isolation from network/web tasks (Core 0)
//   - Scheduler stops automatically if system health degrades,
//     preventing incorrect timing-based automation during clock sync issues
//   - Time logging compiled out in release builds (#ifdef DEBUG)
//==============================================================================
void schedulerTask(void *pvParameters) {   
    DEBUG_PRINTLN(F("[SCHEDULER TASK] Scheduler task started on Core 1"));    
    for (;;) {
        if (isSystemHealthy ()) {
          #ifdef DEBUG
            time_t nowSec = time(nullptr);
            struct tm tmNow;
            localtime_r(&nowSec, &tmNow);
            String clockDisplay = (tmNow.tm_hour < 10 ? "0" : "") + String(tmNow.tm_hour) + ":" + 
                      (tmNow.tm_min < 10 ? "0" : "") + String(tmNow.tm_min) + + ":" + 
                      (tmNow.tm_sec < 10 ? "0" : "") +String(tmNow.tm_sec);
            DEBUG_PRINTF("[SCHEDULER TASK] Scheduler is running at: %s\n",clockDisplay);
          #endif
          isSchedulerRunning =true;
          checkAllSchedules();     
        }  
        else
        {
          DEBUG_PRINTLN(F("[SCHEDULER TASK] Scheduler is stopped"));
          isSchedulerRunning =false;      
        } 
        vTaskDelay(pdMS_TO_TICKS(SCHEDULER_TICK));        
    } 
}
//---37=========================================================================
//+++38=========================================================================
// checkAllSchedules
//==============================================================================
// Purpose:
//   Scan all registered units for scheduled events matching the current
//   time and trigger appropriate relay commands. Called every 20 seconds
//   by schedulerTask but only executes once per minute.
//
// Parameters: None
//
// Operation:
//   1. Time Acquisition:
//      - Retrieves current local time from ESP32 system clock
//      - Returns immediately if time unavailable
//   2. Duplicate Prevention:
//      - Calculates current time as total minutes since midnight
//      - Compares with lastProcessedMinute static variable
//      - Skips execution if already processed this minute
//      - Updates lastProcessedMinute on first execution of new minute
//   3. Schedule Evaluation:
//      - Loop starts at unit index 1 — unit 0 (Group slot) is always skipped
//      For each unit, skip if:
//        - MAC address equals "Unknown", OR
//        - MAC address length is not 12 characters
//      For each remaining registered unit:
//        - Iterates through eventsPerDay (4) schedule slots
//        - Skips inactive events (minutes == -1)
//        - Skips disabled events (enabled == false)
//        - Compares event time with currentTotalMinutes
//        - On match:
//            - Set units[u].state to "?" (transition state — waiting for
//              hardware confirmation before UI shows ON or OFF)
//            - Call broadcastSlave(u, target) — unit index passed directly,
//              no offset applied
//            - Log trigger details in DEBUG builds (time, unit, name, state)
//
// Time Resolution:
//   - Minute-level precision (seconds ignored)
//   - Uses tm_wday for day-of-week (0=Sunday, 6=Saturday)
//   - Timezone-aware via applyTimezone() configuration
//
// Schedule Data Structure:
//   scheduleRAM[unit][day][event].minutes = time in minutes (0-1439), -1 = inactive
//   scheduleRAM[unit][day][event].turnOn  = relay target state
//   scheduleRAM[unit][day][event].enabled = event active flag (false = skip)
//
// Side Effects:
//   - Updates static lastProcessedMinute (prevents duplicate triggers)
//   - Modifies units[u].state in RAM
//   - Transmits ESP-NOW commands to slave relays via broadcastSlave()
//   - Debug trigger log compiled out in release builds (#ifdef DEBUG)
//
// Returns: void
//
// Notes:
//   - Unit 0 (Group slot) is unconditionally excluded from schedule evaluation
//   - Only processes units with 12-char non-"Unknown" MAC addresses
//   - Events with enabled == false are silently skipped
//   - Multiple events can trigger in same minute if configured for same time
//   - Broadcasts continue even if slave offline (acknowledgment handled separately)
//   - Unit index passed directly to broadcastSlave() with no offset (0-based)
//==============================================================================
void checkAllSchedules() {
    struct tm now;  
    if (!getLocalTime(&now)) {
        return; 
    }

    static int lastProcessedMinute = -1;
    int currentTotalMinutes = (now.tm_hour * 60) + now.tm_min;

    // Only run once per minute
    if (currentTotalMinutes == lastProcessedMinute) {
        return;  
    }
    lastProcessedMinute = currentTotalMinutes;
    int currentDay = now.tm_wday;

    // Start at 1: Skip Unit 0 (Group/System)
    for (int u = 1; u < maxUnits; u++) {
        
        // Safety: Only check units that are actually registered/known
        if (units[u].mac == "Unknown" || units[u].mac.length() != 12) {
            continue;  
        }

        for (int e = 0; e < eventsPerDay; e++) {
            int16_t eMin = scheduleRAM[u][currentDay][e].minutes;
            bool isEnabled = scheduleRAM[u][currentDay][e].enabled; 
            
            if (eMin != -1 && isEnabled && eMin == currentTotalMinutes) {
                bool target = scheduleRAM[u][currentDay][e].turnOn;
                
                // 1. Set to transition state in RAM
                // This lets the Web UI show we are waiting for hardware confirmation
                units[u].state = "?"; 
                
                // 2. Execute transmission via Broadcast (filtered by Unit ID)
                // Passing 'u' directly matches your 1-16 ID logic
                broadcastSlave((byte)u, target);

                #ifdef DEBUG
                    char tBuf[20];
                    strftime(tBuf, sizeof(tBuf), "%H:%M:%S", &now);
                    DEBUG_PRINTF("[%s] [SCHEDULER] Unit %d (%s) triggered %s. Sent '?' waiting for reply.\n", 
                                 tBuf,                    
                                 u, 
                                 units[u].name.c_str(),   
                                 target ? "ON" : "OFF"); 
                #endif
            } 
        } 
    } 
}
//---38=========================================================================
//+++39=========================================================================
// parseStringToRAM
//==============================================================================
// Purpose:
//   Parse a comma-separated schedule string from NVS and populate the
//   scheduleRAM array for a specific unit and day. Converts persistent
//   storage format into runtime schedule data structure.
//
// Parameters:
//   u   (int)    - Unit index (0-based, range: 0 to maxUnits-1)
//   d   (int)    - Day index (0-based, 0=Sunday, 6=Saturday)
//   raw (String) - CSV string from NVS (format: "min1,state1,en1,min2,state2,en2,...")
//
// Returns: void
//
// Operation:
//   1. Iterates eventsPerDay times (one pass per event slot):
//      - Looks for comma1 (separates minutes from turnOn)
//      - If no comma found: marks event as inactive
//          * minutes = -1, turnOn = false, enabled = true (default)
//      - If comma1 found: extracts minutes value
//          * Looks for comma2 (separates turnOn from enabled)
//          * If no comma2: sets turnOn = false, enabled = true, ends parsing
//          * If comma2 found: parses turnOn ("1" = ON, "0" = OFF)
//              - Looks for comma3 (separates enabled from next event)
//              - Extracts enabled value: true unless explicitly "0"
//              - Advances startIndex to next event or end of string
//
// Input Format Example:
//   "420,1,1,480,0,1,1020,1,0,1080,0,1"
//   → Event 0: 420 minutes (07:00), ON,  enabled
//   → Event 1: 480 minutes (08:00), OFF, enabled
//   → Event 2: 1020 minutes (17:00), ON,  disabled
//   → Event 3: 1080 minutes (18:00), OFF, enabled
//
// Side Effects:
//   - Overwrites scheduleRAM[u][d][] entries (eventsPerDay events per day)
//   - No NVS writes (read-only operation)
//
// Called By:
//   - loadNVS()            - during system startup for all units/days
//   - handleSaveSchedule() - after web form submission for single unit/day
//
// Notes:
//   - Empty or short strings result in remaining events set to inactive defaults
//   - enabled defaults to true unless the stored value is explicitly "0"
//   - Loop limit scales automatically with eventsPerDay constant (currently 4)
//   - No validation of minutes range (0-1439) — caller responsible
//==============================================================================
void parseStringToRAM(int u, int d, String raw) {
    raw.trim();
    int startIndex = 0;

    for (int e = 0; e < eventsPerDay; e++) {
        int comma1 = (raw.length() > 0) ? raw.indexOf(',', startIndex) : -1;

        if (comma1 == -1) {
            scheduleRAM[u][d][e].minutes = -1;
            scheduleRAM[u][d][e].turnOn = false;
            scheduleRAM[u][d][e].enabled = true;
            continue; 
        }

        scheduleRAM[u][d][e].minutes = raw.substring(startIndex, comma1).toInt();

        int comma2 = raw.indexOf(',', comma1 + 1);
        if (comma2 == -1) {
            scheduleRAM[u][d][e].turnOn = false;
            scheduleRAM[u][d][e].enabled = true;
            startIndex = raw.length();
        } else {
            scheduleRAM[u][d][e].turnOn = (raw.substring(comma1 + 1, comma2) == "1");

            int comma3 = raw.indexOf(',', comma2 + 1);
            String enabledVal = (comma3 == -1) ? raw.substring(comma2 + 1) : raw.substring(comma2 + 1, comma3);
            
            scheduleRAM[u][d][e].enabled = (enabledVal != "0");
            
            if (comma3 == -1) startIndex = raw.length();
            else startIndex = comma3 + 1;
        }
    }
}
//---39=========================================================================
//+++40=========================================================================
// applyTimezone
//==============================================================================
// Purpose:
//   Configure the ESP32 system timezone based on user-selected region,
//   including automatic daylight saving time (DST) transitions. Applies
//   POSIX TZ strings to the C library timezone system.
//
// Parameters: None (reads from config.tzRegion)
//
// Operation:
//   1. Match config.tzRegion string to predefined timezone database
//   2. Set TZ environment variable with POSIX timezone specification
//   3. Call tzset() to apply changes to system time functions
//
// Supported Timezones:
//   CET  - Central European Time (UTC+1/+2 with DST)
//   GMT  - Greenwich Mean Time (UTC+0/+1 with BST)
//   EST  - US Eastern (UTC-5/-4 with DST)
//   CST  - US Central (UTC-6/-5 with DST)
//   MST  - US Mountain (UTC-7/-6 with DST)
//   PST  - US Pacific (UTC-8/-7 with DST)
//   AEST - Australian Eastern (UTC+10/+11 with DST)
//   JST  - Japan Standard Time (UTC+9, no DST)
//   IST  - India Standard Time (UTC+5:30, no DST)
//
// POSIX TZ Format:
//   "STD offset DST,start/time,end/time"
//   Example: "CET-1CEST,M3.5.0/02,M10.5.0/03"
//   - CET:      Standard time name
//   - -1:       UTC offset in POSIX convention (sign is inverted from
//               standard UTC notation: negative = east, positive = west)
//   - CEST:     Daylight time name
//   - M3.5.0/02: Start DST (March, 5th occurrence, Sunday, 02:00)
//   - M10.5.0/03: End DST (October, 5th occurrence, Sunday, 03:00)
//
// Side Effects:
//   - Modifies TZ environment variable
//   - Updates all time functions (localtime, strftime, etc.)
//   - Affects scheduler event timing immediately
//
// Returns: void
//
// Notes:
//   - Called during setup() and after config changes
//   - Must be applied before NTP sync or RTC sync to ensure correct
//     local time conversion
//   - DST transitions handled automatically by C library after tzset()
//   - If config.tzRegion does not match any entry, TZ is not set
//     and system retains previous timezone (or UTC if first boot)
//==============================================================================
void applyTimezone() {
    if (config.tzRegion == "CET")  
        setenv("TZ", "CET-1CEST,M3.5.0/02,M10.5.0/03", 1);
    else if (config.tzRegion == "GMT")  
        setenv("TZ", "GMT0BST,M3.5.0/01,M10.5.0/02", 1);
    else if (config.tzRegion == "EST")  
        setenv("TZ", "EST5EDT,M3.2.0/02,M11.1.0/02", 1);
    else if (config.tzRegion == "CST")  
        setenv("TZ", "CST6CDT,M3.2.0/02,M11.1.0/02", 1);
    else if (config.tzRegion == "MST")  
        setenv("TZ", "MST7MDT,M3.2.0/02,M11.1.0/02", 1);
    else if (config.tzRegion == "PST")  
        setenv("TZ", "PST8PDT,M3.2.0/02,M11.1.0/02", 1);
    else if (config.tzRegion == "AEST") 
        setenv("TZ", "AEST-10AEDT,M10.1.0/02,M4.1.0/03", 1);
    else if (config.tzRegion == "JST")  
        setenv("TZ", "JST-9", 1);
    else if (config.tzRegion == "IST")  
        setenv("TZ", "IST-5:30", 1);
    tzset(); 
}
//---40=========================================================================
//+++41=========================================================================
// syncNtpToRtc
//==============================================================================
// Purpose:
//   Synchronize the hardware DS3231 RTC module with the ESP32 system clock
//   after successful NTP time acquisition. Ensures RTC maintains accurate
//   time during WiFi disconnections and power cycles.
//
// Parameters: None
// Returns:    void
//
// Operation:
//   1. Check if RTC is available — return if not
//   2. Retrieve current Unix timestamp from ESP32 system clock via time(nullptr)
//   3. Validate timestamp is reasonable (>= 1704067200, Jan 1, 2024 UTC)
//      - If invalid: log skip and return
//   4. Convert Unix time to DateTime object (RTClib format)
//   5. Write synchronized time to DS3231 RTC via rtc.adjust()
//   6. Set isClockSynced = true (marks system time as synchronized)
//   7. Log success
//
// Time Validation:
//   Minimum timestamp: 1704067200 (Jan 1, 2024 00:00:00 UTC)
//   - Prevents writing invalid time if NTP sync failed
//   - Ensures RTC doesn't get set to 1970 epoch (default unsynced time)
//
// Time Format:
//   - Input:   Unix timestamp (seconds since Jan 1, 1970 UTC)
//   - Storage: RTC stores UTC time internally
//   - Display: Timezone conversion handled by applyTimezone() + localtime()
//
// Side Effects:
//   - Writes to DS3231 RTC registers via I2C (Wire bus)
//   - Sets global isClockSynced = true (used by isSystemHealthy())
//   - Updates RTC's internal oscillator reference
//
// Called By:
//   - wifiWatchdogTask() - every 6 hours when WiFi connected and NTP synced
//
// Notes:
//   - RTC stores UTC time only — local timezone conversion occurs at
//     read-time via ESP32's timezone-aware localtime() function
//   - isClockSynced flag affects scheduler health checks
//==============================================================================
void syncNtpToRtc() {
    if (!isRTCavailable) {
        DEBUG_PRINTLN("[NTP→RTC] Skipped: RTC not available.");
        return;
    }

    time_t now = time(nullptr);
    if (now < 1704067200) {   // 2024-01-01
        DEBUG_PRINTLN("[NTP→RTC] Skipped: NTP time invalid.");
        return;
    }

    rtc.adjust(DateTime(now));
    isClockSynced = true;

    DEBUG_PRINTLN("[NTP→RTC] RTC updated from NTP.");
}
//---41=========================================================================
//+++42=========================================================================
// setupRTC
//==============================================================================
// Purpose:
//   Initialize the DS3231 hardware Real-Time Clock module via I2C and
//   verify it is actively responding. Sets global availability flags
//   used by scheduler health checks.
//
// Operation:
//   1. Call rtc.begin() to initialize DS3231 via RTClib:
//      - Detects DS3231 presence on I2C bus
//      - If fails: set isRTCavailable = false, isRTCpresent = false, return
//   2. Call getRTCTemperature() to verify active I2C communication:
//      - Performs live register read from DS3231
//      - If returns NAN: set isRTCavailable = false, isRTCpresent = false, return
//   3. Both checks passed:
//      - Set isRTCavailable = true, isRTCpresent = true
//
// Why Two-Stage Initialization?
//   - rtc.begin() confirms DS3231 is present on the bus
//   - getRTCTemperature() confirms DS3231 is actively responding
//   - A device can appear present but fail to return valid data
//   - Both must succeed before scheduler is allowed to run
//
// I2C Configuration:
//   - Bus: Wire (initialized in setup() with SDA_PIN/SCL_PIN)
//   - Address: 0x68 (DS3231 fixed address)
//   - Pins: GPIO 8 (SDA), GPIO 9 (SCL)
//
// Side Effects:
//   - Updates global isRTCavailable (used by isSystemHealthy())
//   - Updates global isRTCpresent (used for hardware presence tracking)
//   - Updates global rtcTemperature (via getRTCTemperature())
//   - Performs I2C transactions on Wire bus
//
// Returns: void
//
// Failure Modes:
//   Common causes of initialization failure:
//   - DS3231 not physically connected
//   - I2C wiring error (SDA/SCL swapped or not pulled up)
//   - Power supply issue to RTC module
//   - I2C bus conflict with other devices
//
// Called By:
//   - setup() - Before scheduler task creation
//
// Post-Conditions:
//   On success:
//   - isRTCavailable = true, isRTCpresent = true
//   - rtcTemperature contains valid reading
//   - Scheduler permitted to run
//   
//   On failure:
//   - isRTCavailable = false, isRTCpresent = false
//   - Scheduler remains disabled (isSchedulerRunning = false)
//   - Web interface displays RTC status as "● ERROR"
//   - System continues operating without RTC
//
// Notes:
//   - isRTCavailable and isRTCpresent are both set together here
//   - getRTCTemperature() may update these flags independently
//     during normal operation (live I2C health monitoring)
//==============================================================================
void setupRTC() {
    DEBUG_PRINTLN("[SETUP RTC] Probing RTC...");

    if (!rtc.begin()) {
        isRTCavailable = false;
        isRTCpresent   = false;
        DEBUG_PRINTLN("[SETUP RTC] RTC not detected at boot.");
        return;
    }

    float t = getRTCTemperature();
    if (isnan(t)) {
        isRTCavailable = false;
        isRTCpresent   = false;
        DEBUG_PRINTLN("[SETUP RTC] RTC not responding.");
        return;
    }

    isRTCavailable = true;
    isRTCpresent   = true;
    DEBUG_PRINTLN("[SETUP RTC] RTC detected and responding.");
}

//---42=========================================================================
//+++43=========================================================================
// syncEspFromRtc
//==============================================================================
// Purpose:
//   Synchronize the ESP32 system clock from the DS3231 hardware RTC during
//   system startup. Provides accurate time immediately after boot before
//   NTP synchronization occurs.
//
// Parameters: None
// Returns:    void
//
// Operation:
//   1. Check if RTC is available — return if not
//   2. Read current time from DS3231 RTC via rtc.now()
//   3. Validate RTC time is reasonable (year >= 2025)
//      - If invalid: log skip and return (do NOT disable RTC)
//   4. Extract Unix timestamp via now.unixtime()
//   5. Construct timeval struct:
//      - tv_sec:  Unix timestamp from RTC (seconds)
//      - tv_usec: 0 (RTC has 1-second resolution, no microseconds)
//   6. Write timestamp to ESP32 system clock via settimeofday(&tv, nullptr)
//   7. Apply timezone conversion rules via tzset()
//   8. Set isClockSynced = true (marks system time as synchronized)
//   9. Log success
//
// Time Validation:
//   Minimum year: 2025 (rejects RTC year < 2025)
//   - Prevents accepting time if RTC lost battery or reset
//   - More conservative than syncNtpToRtc() which uses 2024
//
// Time Flow:
//   RTC (UTC) → ESP32 System Clock (UTC) → localtime() → Local Time
//
// Side Effects:
//   - Updates ESP32 internal system clock (affects time() and localtime())
//   - Sets global isClockSynced = true (used by isSystemHealthy())
//   - Applies timezone conversion rules from applyTimezone()
//   - Enables immediate scheduler operation without waiting for NTP
//
// Called By:
//   - setup() - once during boot, after setupRTC() and applyTimezone()
//
// Notes:
//   - RTC maintains time during ESP32 power-off via CR2032 battery
//   - Allows scheduler to function immediately on boot even without WiFi
//   - System clock runs independently after sync but will drift over time
//   - NTP periodically re-syncs RTC (every 6 hours via wifiWatchdogTask)
//   - isClockSynced flag affects scheduler health checks
//==============================================================================
void syncEspFromRtc() {
    if (!isRTCavailable) {
        DEBUG_PRINTLN("[RTC→ESP] Skipped: RTC not available.");
        return;
    }

    DateTime now = rtc.now();

    // Only skip if time is invalid — do NOT disable RTC
    if (now.year() < 2025) {
        DEBUG_PRINTLN("[RTC→ESP] RTC time invalid → skipping.");
        return;
    }

    struct timeval tv;
    tv.tv_sec = now.unixtime();
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
    tzset();

    isClockSynced = true;
    DEBUG_PRINTLN("[RTC→ESP] ESP time updated from RTC.");
}


//---43=========================================================================
//+++44=========================================================================
// dumpFullSystemState
//==============================================================================
// Purpose:
//   Comprehensive diagnostic function that prints complete system state to
//   serial console. Used for debugging configuration issues, verifying NVS
//   persistence, and auditing automation schedules.
//
// Parameters: None
// Returns:    void
//
// Output Sections:
//   1. CORE SYSTEM:
//      - Timezone region (config.tzRegion)
//      - mDNS hostname (config.mdnsName)
//      - WiFi operating mode (config.wifiMode: "AP" or "STA")
//      - Web interface credentials (config.webUser, config.webPass)
//      - RTC temperature offset (config.rtcTempOffset)
//
//   2. NETWORK CONNECTIVITY:
//      - Station mode WiFi credentials (config.staSSID, config.staPass)
//      - Access Point credentials (config.apSSID, config.apPass)
//      - MQTT broker configuration (mqttIP, mqttDNS, mqttTopic, mqttUser, mqttPass)
//
//   3. UNIT REGISTRY (NVS vs RAM Comparison):
//      - For each unit (0 to maxUnits-1, 0-based):
//          - Opens "units" namespace in read-only mode
//          - Reads "uName<i>" from NVS (no offset, direct 0-based key)
//          - Compares NVS value with units[i].name from RAM
//          - Displays units[i].mac
//      - Index 0 = Group slot ("Group" name)
//      - Closes "units" namespace after loop
//
//   4. UNIT 0 GROUP REGISTRY (NVS vs RAM Comparison):
//      - Opens "group_reg" namespace in read-only mode
//      - For each group member slot (0 to maxGroupMembers-1):
//          - Reads "gName<i>" and "gMac<i>" from NVS
//          - Compares with groupMembers[i].name and groupMembers[i].mac
//          - Skips slots where both RAM mac and NVS mac are empty
//      - Closes "group_reg" namespace after loop
//
//   5. MASTER REGISTRY:
//      - For each master (0 to maxMasters-1):
//          - masters[i].number (1-based ID)
//          - masters[i].name (friendly name)
//          - masters[i].mac (12-char hex MAC)
//          - masters[i].state ("Alive", "Battery Low", "?")
//
//   6. AUTOMATION SCHEDULES:
//      - For each unit, day, and event slot:
//          - Skip if scheduleRAM[u][d][e].minutes == -1 (inactive)
//          - Display unit number (u+1, 1-based display)
//          - Display day name (Sun–Sat), event index
//          - Convert minutes to HH:MM format
//          - Display action (ON or OFF) and enabled state (TRUE or FALSE)
//      - Shows "(No schedules active in RAM)" if none found
//
// Side Effects:
//   - Opens/closes "units" and "group_reg" NVS namespaces in read-only mode
//   - Generates ~200+ lines of serial output
//   - No system state modifications
//
// Usage Context:
//   - Call manually from setup() for boot diagnostics
//   - Insert before ESP.restart() to capture pre-reset state
//   - Use during development to verify configuration changes
//   - Helpful for remote debugging via serial monitor
//
// Security Warning:
//   - Reveals sensitive data (passwords, WiFi credentials) in serial output
//   - Remove or comment out before production deployment
//   - Serial output is NOT encrypted
//
// Notes:
//   - Read-only operation — safe to call at any time
//   - Output format designed for human readability, not parsing
//   - scheduleRAM displayed directly (no NVS read for schedules)
//   - Unit registry uses 0-based keys (uName0 = Group slot)
//   - Group registry skips empty slots (both RAM and NVS MAC empty)
//   - Schedule output includes enabled field alongside ON/OFF state
//==============================================================================
void dumpFullSystemState() {
    Serial.println(F("\n======================================================="));
    Serial.println(F("          SYSTEM WIDE NVS & RAM DEEP DEBUG           "));
    Serial.println(F("======================================================="));
    Serial.printf(">> CORE SYSTEM\n");
    Serial.printf("   Region:       %s\n", config.tzRegion.c_str());
    Serial.printf("   mDNS Host:    %s.local\n", config.mdnsName.c_str());
    Serial.printf("   WiFi Mode:    %s\n", config.wifiMode.c_str());
    Serial.printf("   Web Auth:     User: %s | Pass: %s\n", config.webUser.c_str(), config.webPass.c_str());
    Serial.printf("   Temp Offset:  %.2f\n", config.rtcTempOffset);
    Serial.println(F("\n>> NETWORK CONNECTIVITY"));
    Serial.printf("   STA (Router): SSID: %s | Pass: %s\n", config.staSSID.c_str(), config.staPass.c_str());
    Serial.printf("   AP (Internal):SSID: %s | Pass: %s\n", config.apSSID.c_str(), config.apPass.c_str());
    Serial.printf("   MQTT Broker:  IP: %s | DNS: %s | Topic: %s | User: %s | PASS: %s\n",
                  config.mqttIP.c_str(), config.mqttDNS.c_str(), config.mqttTopic.c_str(), config.mqttUser.c_str(), config.mqttPass.c_str());               
    Serial.println(F("\n>> UNIT REGISTRY (NVS vs RAM Comparison)"));
    Serial.println(F("   ID | Key Name | NVS Stored Value | RAM Current Value | MAC Address"));
    Serial.println(F("   ---|----------|------------------|-------------------|------------"));
    prefs.begin("units", true);
    for (int i = 0; i < maxUnits; i++) {
        int id = i;
        String key = "uName" + String(id);
        String nvsVal = prefs.getString(key.c_str(), "NOT_FOUND");
        Serial.printf("   %02d | %-8s | %-16s | %-17s | %s\n",
                      id,
                      key.c_str(),
                      nvsVal.c_str(),
                      units[i].name.c_str(),
                      units[i].mac.c_str());
    }
    prefs.end();
    Serial.println(F("\n>> UNIT 0 GROUP REGISTRY (Group Members)"));
    Serial.println(F("   ID | Key Name | NVS Stored Value | RAM Current Value | MAC Address"));
    Serial.println(F("   ---|----------|------------------|-------------------|------------"));
    prefs.begin("group_reg", true);
    for (int i = 0; i < maxGroupMembers; i++) {
        String key = "gName" + String(i);
        String macKey = "gMac" + String(i);
        String nvsName = prefs.getString(key.c_str(), "NOT_FOUND");
        String nvsMac  = prefs.getString(macKey.c_str(), "");
        
        if (groupMembers[i].mac != "" || nvsMac != "") {
            Serial.printf("   %02d | %-8s | %-16s | %-17s | %s\n",
                          i,
                          key.c_str(),
                          nvsName.c_str(),
                          groupMembers[i].name.c_str(),
                          groupMembers[i].mac.c_str());
        }
    }
    prefs.end();    
    Serial.println(F("\n>> MASTER REGISTRY (Remotes)"));
    for (int i = 0; i < maxMasters; i++) {
        Serial.printf("   [%02d] Name: %-15s | MAC: %s | Status: %s\n",
                      masters[i].number,
                      masters[i].name.c_str(),
                      masters[i].mac.c_str(),
                      masters[i].state.c_str());
    }
    Serial.println(F("\n>> AUTOMATION SCHEDULES"));
    bool foundAny = false;
    for (int u = 0; u < maxUnits; u++) {
        for (int d = 0; d < 7; d++) {
            for (int e = 0; e < eventsPerDay; e++) {
                if (scheduleRAM[u][d][e].minutes != -1) {
                    foundAny = true;
                    int h = scheduleRAM[u][d][e].minutes / 60;
                    int m = scheduleRAM[u][d][e].minutes % 60;
                    const char* days[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
                    Serial.printf("   Unit %d | %s | Event %d: %02d:%02d -> %s -> %s\n",
                                  u + 1,
                                  days[d],
                                  e,
                                  h,
                                  m,
                                  scheduleRAM[u][d][e].turnOn ? "ON" : "OFF",
                                  scheduleRAM[u][d][e].enabled ? "TRUE": "FALSE");
                }
            }
        }
    }
    if (!foundAny) {
        Serial.println(F("   (No schedules active in RAM)"));
    }
    Serial.println(F("=======================================================\n"));
}
//---44=========================================================================
//+++45=========================================================================
// dumpRTCtoSerial
//==============================================================================
// Purpose:
//   Low-level diagnostic function that reads and displays the complete
//   DS3231 RTC register state directly via I2C. Used for troubleshooting
//   clock accuracy, oscillator health, and hardware failures.
//
// Parameters: None
// Returns:    void
//
// Operation:
//   1. I2C Presence Test:
//      - Begin I2C transmission to DS3231_ADDRESS (0x68)
//      - Point to register 0x00
//      - Check endTransmission() result
//      - If failure: log "RTC NOT FOUND" and return
//   
//   2. Register Dump:
//      - Request 19 bytes from DS3231 starting at register 0x00
//      - Read into raw[] array (captures full register state)
//   
//   3. Parsed Output to Serial:
//      - Raw BCD date/time from registers 0x00-0x06
//      - Status register (0x0F) with flag decoding:
//          - Bit 7 (0x80): Oscillator Stop Flag
//          - Bit 3 (0x08): Busy (temperature conversion)
//      - Control register (0x0E) value
//      - Internal temperature from registers 0x11-0x12
//      - RTClib-parsed UTC time via rtc.now() for comparison
//
// Register Map (19 bytes read):
//   0x00: Seconds (BCD)
//   0x01: Minutes (BCD)
//   0x02: Hours (BCD, 24h format)
//   0x03: Day of week (1-7)
//   0x04: Date (1-31, BCD)
//   0x05: Month (1-12, BCD)
//   0x06: Year (00-99, BCD, represents 2000-2099)
//   0x07-0x0D: Alarm 1 & 2 settings (not decoded)
//   0x0E: Control register
//   0x0F: Status register
//   0x10: Aging offset
//   0x11: Temperature MSB (signed)
//   0x12: Temperature LSB (bits 7:6 only, 0.25°C resolution)
//
// Status Register Flags:
//   Bit 7 (0x80): Oscillator Stop Flag (OSF)
//                 - Set when oscillator stopped (power loss/battery dead)
//                 - Time is invalid when this flag is set
//   Bit 3 (0x08): Busy flag
//                 - Set during temperature conversion (~200ms)
//
// Temperature Calculation:
//   - Formula: temp = raw[17] + ((raw[18] >> 6) × 0.25)
//   - Resolution: 10-bit (0.25°C per LSB)
//   - Range: -128°C to +127°C
//   - MSB is signed integer part, LSB bits [7:6] are fractional
//
// Side Effects:
//   - Performs I2C read transaction (19 bytes)
//   - Generates formatted diagnostic output to Serial (~10 lines)
//   - No RTC register modifications (read-only operation)
//
// Usage Context:
//   - Call from setup() to verify RTC initialization
//   - Debug clock drift or battery backup issues
//   - Verify OSF flag after battery replacement
//   - Troubleshoot I2C communication problems
//
// Notes:
//   - OSF flag set means clock lost power and time is INVALID
//   - Must clear OSF and re-sync time after detecting this condition
//   - Read-only operation — safe to call at any time
//   - BCD
void dumpRTCtoSerial() {
    Wire.beginTransmission(DS3231_ADDRESS);
    Wire.write(0x00);
    if (Wire.endTransmission() != 0) {
        Serial.println(F("!!! [DUMP] RTC NOT FOUND AT ADDRESS 0x68 !!!"));
        return;
    }
    Wire.requestFrom(DS3231_ADDRESS, 19);
    uint8_t raw[19];
    for (int i = 0; i < 19; i++) {
        raw[i] = Wire.read();
    }
    Serial.println(F("\n======= DS3231 HARDWARE DUMP ======="));
    Serial.printf("  RAW DATE/TIME (BCD): 20%02x-%02x-%02x %02x:%02x:%02x\n",
                  raw[6],
                  raw[5] & 0x7F,
                  raw[4],
                  raw[2] & 0x3F,
                  raw[1],
                  raw[0]);
    uint8_t status = raw[15];
    Serial.printf("  STATUS REG: 0x%02X (", status);
    if (status & 0x80) Serial.print(F("OSCILLATOR STOPPED! "));
    if (status & 0x08) Serial.print(F("BUSY "));
    Serial.println(F("OK)"));
    Serial.printf("  CONTROL REG: 0x%02X\n", raw[14]);
    float temp = raw[17] + ((raw[18] >> 6) * 0.25);
    Serial.printf("  INTERNAL TEMP: %.2f °C\n", temp);
    DateTime dt = rtc.now();
    Serial.printf("  RTCLIB TIME (UTC): %04d-%02d-%02d %02d:%02d:%02d\n",
                  dt.year(), dt.month(), dt.day(),
                  dt.hour(), dt.minute(), dt.second());
    Serial.println(F("====================================\n"));
}
//---45=========================================================================
//+++46=========================================================================
// getRTCTemperature
//==============================================================================
// Purpose:
//   Read the DS3231's internal temperature sensor and apply calibration
//   offset. Updates RTC availability status based on I2C communication
//   success. Temperature displayed on web interface main page.
//
// Operation:
//   1. I2C Transaction Setup:
//      - Begins transmission to DS3231 at address 0x68
//      - Points to temperature register 0x11 (MSB)
//      - Validates I2C acknowledgment
//   2. Temperature Read:
//      - Requests 2 bytes (MSB + LSB)
//      - MSB: Signed integer part (-128 to +127°C)
//      - LSB: Fractional part in bits [7:6] (0.25°C resolution)
//   3. Calculation:
//      - rawTemp = MSB + (LSB[7:6] × 0.25)
//      - finalTemp = rawTemp + config.rtcTempOffset
//   4. Status Update:
//      - Sets isRTCavailable based on I2C success/failure
//
// Temperature Sensor Specifications:
//   - Resolution: 10-bit (0.25°C per LSB)
//   - Range: -40°C to +85°C (typical DS3231 operating range)
//   - Accuracy: ±3°C (typical)
//   - Update Rate: Once every 64 seconds (automatic)
//
// Calibration:
//   - config.rtcTempOffset: User-configurable offset loaded from NVS
//   - Default: 0.0°C (set by initNVS, adjustable via web interface)
//   - Compensates for PCB heating or sensor variance
//
// Side Effects:
//   - Updates global isRTCavailable flag (true on success, false on failure)
//   - Updates global rtcTemperature (result value or NAN on failure)
//   - Performs I2C read transaction (2 bytes)
//   - isRTCavailable used by isSystemHealthy() for scheduler gating
//
// Returns:
//   float - Temperature in Celsius with offset applied (success)
//           NAN if I2C communication fails
//
// Error Handling:
//   Two failure paths both set isRTCavailable = false and return NAN:
//   - I2C no acknowledgment (endTransmission != 0)
//   - Insufficient bytes returned (Wire.available() < 2)
//
// Parameters: None
//
// Notes:
//   - DS3231 I2C address: 0x68
//   - Temperature register: 0x11 (MSB), 0x12 (LSB) — read as 2-byte block
//   - rtcTempOffset is NVS-backed and persists across reboots
//==============================================================================
float getRTCTemperature() {
    Wire.beginTransmission(DS3231_ADDRESS);
    Wire.write(0x11);

    if (Wire.endTransmission() != 0) {
        // HARD FAILURE: RTC not responding
        isRTCavailable = false;
        rtcTemperature = NAN;
        return rtcTemperature;
    }

    Wire.requestFrom(DS3231_ADDRESS, 2);
    if (Wire.available() < 2) {
        // HARD FAILURE: RTC not giving data
        isRTCavailable = false;
        rtcTemperature = NAN;
        return rtcTemperature;
    }

    // RTC is responding → hardware OK
    isRTCavailable = true;

    int8_t msb = Wire.read();
    uint8_t lsb = Wire.read();

    float rawTemp = msb + ((lsb >> 6) * 0.25);
    rtcTemperature = rawTemp + config.rtcTempOffset;
    return rtcTemperature;
}

//---46=========================================================================
//+++47=========================================================================
// macToString
//==============================================================================
// Converts a 6-byte MAC address array into a 12-character hexadecimal
// string format without delimiters. Used throughout the system for
// MAC address storage, comparison, and display.
//
// Parameters:
//   mac - Pointer to 6-byte MAC address array (e.g., {0xAA,0xBB,...})
//
// Operation:
//   1. Allocates 13-byte character buffer (12 hex chars + null terminator)
//   2. Formats each byte as 2-digit uppercase hexadecimal
//   3. Concatenates into continuous string (no colons/hyphens)
//   4. Returns as Arduino String object
//
// Format Examples:
//   Input:  {0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6}
//   Output: "A1B2C3D4E5F6"
//
//   Input:  {0x00, 0x01, 0x02, 0x03, 0x04, 0x05}
//   Output: "000102030405"
//
// Usage Contexts:
//   - ESP-NOW master ID generation (masterData.masterID)
//   - Unit MAC address storage (units[].mac)
//   - Master controller registration (masters[].mac)
//   - MQTT client ID suffix generation
//   - Debug logging and serial output
//
// Format Rationale:
//   - No delimiters: Compact storage (12 vs 17 bytes with colons)
//   - Uppercase: Consistent comparison without case sensitivity
//   - Fixed length: Simplifies validation (mac.length() == 12)
//
// Side Effects: None (pure conversion function)
//
// Returns:
//   String - 12-character uppercase hexadecimal MAC address
//
// Note: Always produces 12 characters due to %02X formatting.
//       Leading zeros preserved (critical for MAC comparison).
//==============================================================================
String macToString(const uint8_t* mac) {
    char buf[13];  
    snprintf(buf, sizeof(buf), "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return String(buf);
}
//---47=========================================================================
//+++48=========================================================================
// replacePlaceholder
//==============================================================================
// Simple wrapper function for String::replace() used in HTML template
// rendering. Substitutes placeholder tokens with dynamic content when
// building web pages from PROGMEM templates.
//
// Parameters:
//   html        - Reference to HTML string to modify (in-place replacement)
//   placeholder - Token to search for (e.g., "%WEB_NAME_VAL%")
//   value       - Replacement content (e.g., "house_scheduler")
//
// Operation:
//   1. Performs in-place string replacement via String::replace()
//   2. Replaces ALL occurrences of placeholder in html string
//   3. Modifies html parameter directly (pass-by-reference)
//
// Template System Pattern:
//   String body = FPSTR(CONFIG_PAGE_TEMPLATE);  // Load from PROGMEM
//   replacePlaceholder(body, "%STATUS_BOX%", statusBox);
//   replacePlaceholder(body, "%TZ_OPTIONS%", buildTimezoneOptions());
//   replacePlaceholder(body, "%WEB_NAME_VAL%", config.mdnsName);
//   return buildHeader("Config") + body + buildFooter();
//
// Common Placeholders Used:
//   %STATUS_BOX%     - Success/error message div
//   %UNIT_OPTIONS%   - <option> tags for unit selector
//   %WEB_NAME_VAL%   - Current mDNS hostname
//   %MQTT_TOPIC_VAL% - MQTT topic string
//   %TEMP_OFFSET_VAL% - Temperature Offset 
//   %UNIT_ROWS%      - Table rows for unit names
//   %WARNING%        - System warning banners
//
// Side Effects:
//   - Modifies html parameter in-place (passed by reference)
//   - Multiple replacements if placeholder appears multiple times
//
// Returns: void (html parameter modified directly)
//
// Note: Wrapper exists for consistency and potential future enhancement
//       (e.g., logging, validation, or escape handling). Direct call to
//       String::replace() would be functionally equivalent but less
//       maintainable if replacement logic needs to change globally.
//==============================================================================
void replacePlaceholder(String &html, const String &placeholder, const String &value) {
    html.replace(placeholder, value);
}
//---48=========================================================================
//+++49=========================================================================
// buildTimezoneOptions
//==============================================================================
// Generates HTML option elements for timezone selection dropdown
// 
// Creates a series of <option> tags for a timezone selector, covering major
// world regions. Automatically marks the current timezone (from config.tzRegion)
// as selected in the dropdown.
// 
// Returns: String containing HTML <option> elements for all supported timezones
// 
// Note: Supports 9 timezones: CET, GMT, EST, CST, MST, PST, AEST, JST, IST
// Note: Used in the Configuration page timezone selector
//==============================================================================
String buildTimezoneOptions() {
    String html;
    const char* regions[] = {"CET","GMT","EST","CST","MST","PST","AEST","JST","IST"};
    const char* labels[]  = {
        "Central Europe (CET/CEST)",
        "United Kingdom (GMT/BST)",
        "US Eastern (EST/EDT)",
        "US Central (CST/CDT)",
        "US Mountain (MST/MDT)",
        "US Pacific (PST/PDT)",
        "Australia Sydney (AEST/AEDT)",
        "Japan (JST)",
        "India (IST)"
    };
    for (int i = 0; i < 9; i++) {
        html += "<option value='";
        html += regions[i];
        html += "'";
        if (config.tzRegion == regions[i]) html += " selected";
        html += ">";
        html += labels[i];
        html += "</option>";
    }
    return html;
}
//---49=========================================================================
//+++50=========================================================================
// buildUnitRows
//==============================================================================
// Purpose:
//   Generate HTML table rows for unit name configuration inputs. Used in
//   the Configuration page to allow users to customize display names for
//   all registered units (e.g., "Living Room", "Kitchen", etc.).
//
// Parameters: None
// Returns:    String containing HTML <tr> elements with unit IDs and name inputs
//
// Operation:
//   1. For each unit (i = 0 to maxUnits-1, 0-based):
//      - Start <tr><td> with unit index i as display ID
//      - Create text input with attributes:
//          - name:      "uName<i>" (e.g., "uName0", "uName1")
//          - value:     htmlEscape(units[i].name) (XSS protection)
//          - maxlength: MAX_UNIT_NAME_LEN (enforces character limit)
//      - Close </td></tr>
//   2. Return concatenated HTML string
//
// HTML Output Example:
//   <tr><td>0</td><td><input type='text' name='uName0' 
//       value='Group' maxlength='20'></td></tr>
//   <tr><td>1</td><td><input type='text' name='uName1' 
//       value='Living Room' maxlength='20'></td></tr>
//   ...
//
// Security:
//   - htmlEscape() applied to all unit names to prevent XSS attacks
//   - maxlength attribute enforces MAX_UNIT_NAME_LEN client-side
//   - Server-side validation should also occur in form handler
//
// Called By:
//   - buildConfigPage() - when generating configuration web page
//
// Notes:
//   - Uses 0-based indexing for both display (i) and units[] array access
//   - Index 0 = Group slot (name defaults to "Group")
//   - No buffer pre-allocation — String grows dynamically via concatenation
//   - MAX_UNIT_NAME_LEN constant defined elsewhere (typically 20-32 chars)
//   - htmlEscape() must handle <, >, &, ", ' characters at minimum
//==============================================================================
String buildUnitRows() {
    String rows = "";
    for (int i = 0; i <maxUnits; i++) {
        rows += "<tr>";
        rows += "<td>" + String(i) + "</td>";
        rows += "<td>";
        rows += "<input type='text' name='uName" + String(i) + "' ";
        rows += "value='" + htmlEscape(units[i].name) + "' ";
        rows += "maxlength='" + String(MAX_UNIT_NAME_LEN) + "'>";
        rows += "</td>";
        rows += "</tr>";
    }
    return rows;
}
//---50=========================================================================
//+++51=========================================================================
// isSystemHealthy
//==============================================================================
// Purpose:
//   Check if the system is in a healthy state for normal operation. Used
//   primarily by schedulerTask to determine if automated scheduling should
//   run or be suspended.
//
// Parameters: None
//
// Returns:
//   true  - All health checks pass, system ready for normal operation
//   false - Critical issue detected, scheduler should suspend
//
// Health Checks Performed:
//   1. System Time Validity:
//      - Retrieve current time via time(nullptr)
//      - Convert to local time via localtime_r()
//      - Check if timeinfo.tm_year + 1900 >= 2025
//      - If fails: return false (time not synchronized yet)
//   
//   2. ESP-NOW Availability:
//      - Call isEspNowAvailable()
//      - Checks both isEspNowOK and channelMismatchFlag
//      - If fails: return false (ESP-NOW not operational)
//   
//   3. If both pass: return true
//
// Year Validation:
//   - Minimum year: 2025
//   - Indicates successful time sync (NTP or RTC)
//   - Prevents scheduler from running with invalid/default time
//   - Year < 2025 means time() is still at default or stale value
//
// RTC Availability:
//   - NOT checked by this function (intentional design choice)
//   - System can be healthy even if isRTCavailable == false
//   - Time validity checked directly via year >= 2025 instead
//   - RTC failure does not prevent scheduler if system time is valid
//
// Called By:
//   - schedulerTask() - every 20 seconds before processing schedules
//
// Notes:
//   - Does NOT check isClockSynced flag — validates time directly via year
//   - Does NOT check isRTCavailable — system can operate without RTC
//     if ESP32 system clock has been synced from NTP
//   - schedulerTask sets isSchedulerRunning based on this return value
//==============================================================================
boolean isSystemHealthy() {
    // 1. Check if the clock is valid (NTP or RTC)
    // We use the same 2025 check you already have
    time_t now = time(nullptr);
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);
    
    if (timeinfo.tm_year + 1900 < 2025) {
        // If year is invalid, we don't have a valid time source yet
        return false; 
    }

    // 2. Check ESP-NOW driver status
    if (!isEspNowAvailable()) {
        return false;
    }

    // If we have valid time and ESP-NOW is ready, the system is healthy
    // Even if isRTCavailable is false!
    return true; 
}
//---51=========================================================================
//+++52=========================================================================
// lockEspNowChannel
//==============================================================================
// Purpose:
//   Force WiFi radio to operate on the ESP-NOW dedicated channel. Critical
//   for maintaining ESP-NOW communication with slave devices, which all must
//   be on the same WiFi channel.
//
// Parameters: None
// Returns:    void
//
// Operation:
//   1. Call esp_wifi_set_channel(ESPNOW_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE)
//      - Forces radio to channel 6 (ESPNOW_WIFI_CHANNEL constant)
//      - Uses 20MHz channel width (no HT40 wide channel)
//   2. Clear channelMismatchFlag = false (reset any previous mismatch detection)
//   3. Update ipString with current AP IP address via WiFi.softAPIP()
//
// Channel Configuration:
//   - Channel: ESPNOW_WIFI_CHANNEL (6, hardcoded)
//   - Width: 20MHz (WIFI_SECOND_CHAN_NONE)
//   - No HT40 secondary channel (better compatibility)
//
// Called By:
//   - setupWiFi()            - after AP start and after STA connection
//   - updateEspNowInterface() - after WiFi mode changes
//
// Why This Is Critical:
//   - ESP-NOW requires all devices (master and slaves) on same channel
//   - WiFi mode changes (AP → STA) can cause automatic channel switching
//   - Router on different channel will pull STA to that channel
//   - Must re-lock after any WiFi.begin() or mode change
//
// Side Effects:
//   - Forces WiFi radio to channel 6 (may disconnect STA if router on
//     different channel)
//   - Clears channelMismatchFlag (used by isEspNowAvailable())
//   - Updates ipString global with current AP IP address
//
// Notes:
//   - Channel mismatch will disable ESP-NOW communication completely
//   - WIFI_SECOND_CHAN_NONE ensures 20MHz channel (no 40MHz wide mode)
//   - ipString update appears unrelated to channel locking but grouped here
//==============================================================================
void lockEspNowChannel() {
    esp_wifi_set_channel(ESPNOW_WIFI_CHANNEL, WIFI_SECOND_CHAN_NONE);
    channelMismatchFlag = false;
    ipString = WiFi.softAPIP().toString();
}
//---52=========================================================================
//+++53=========================================================================
// isEspNowAvailable
//==============================================================================
// Purpose:
//   Determine if ESP-NOW communication is fully operational by checking both
//   initialization status and WiFi channel compatibility. Updates the global
//   isEspNowActive flag accordingly.
//
// Parameters: None
//
// Returns:
//   true  - ESP-NOW initialized AND no channel mismatch (ready for use)
//   false - ESP-NOW init failed OR channel mismatch detected
//
// Operation:
//   1. Check both conditions:
//      - isEspNowOK == true (ESP-NOW initialized successfully)
//      - channelMismatchFlag == false (router on channel 6)
//   2. If both met:
//      - Set isEspNowActive = true
//      - Log "ESPNOW is Active"
//      - Return true
//   3. If either fails:
//      - Set isEspNowActive = false
//      - Log "ESPNOW is NOT Active"
//      - Return false
//
// Prerequisites (must be called AFTER):
//   1. setupWiFi()   - sets channelMismatchFlag if router channel ≠ 6
//   2. setupESPNOW() - sets isEspNowOK based on initialization success
//   Calling before these functions will always return false (isEspNowOK
//   not yet set).
//
// Failure Scenarios:
//   isEspNowOK == false:
//   - ESP-NOW initialization failed in setupESPNOW()
//   - Or broadcast peer registration failed
//   - Slave communication not possible
//
//   channelMismatchFlag == true:
//   - Router channel ≠ ESPNOW_WIFI_CHANNEL (6)
//   - Internet (STA) works but slaves unreachable
//   - User must reconfigure router to channel 6
//
// Side Effects:
//   - Updates global isEspNowActive to reflect current operational status
//
// Global Variables Read:
//   isEspNowOK:          ESP-NOW init status (set by setupESPNOW)
//   channelMismatchFlag: Channel compatibility (set by setupWiFi)
//
// Global Variables Modified:
//   isEspNowActive:      Current ESP-NOW operational status
//
// Called By:
//   - setup() - final status check after setupESPNOW() completes
//   - Runtime - before ESP-NOW send operations (validation check)
//
// Relationship with Other Functions:
//   setupWiFi()         → sets channelMismatchFlag
//   setupESPNOW()       → sets isEspNowOK
//   isEspNowAvailable() → combines both flags → isEspNowActive
//
// Debug Output:
//   "[ESPNOW CHECK] ESPNOW is Active"      - both conditions met
//   "[ESPNOW CHECK] ESPNOW is NOT Active"  - one or both failed
//
// Notes:
//   - Lightweight check, safe to call frequently
//   - Does not attempt to fix or reinitialize ESP-NOW
//   - No retry logic — returns current status only
//   - channelMismatchFlag can only be resolved by user reconfiguring
//     router to channel 6
//==============================================================================
bool isEspNowAvailable () {
  // Both conditions required: ESP-NOW initialized AND channel matches
  if (isEspNowOK && !channelMismatchFlag)
  {
    isEspNowActive = true;
    DEBUG_PRINTLN ("[ESPNOW CHECK] ESPNOW is Active");
    return true;
  }
  else {
    isEspNowActive = false;
    DEBUG_PRINTLN ("[ESPNOW CHECK] ESPNOW is NOT Active");
    return false;    
  }
}
//---53=========================================================================
//+++54=========================================================================
// initMacIDs
//==============================================================================
// Purpose:
//   Read the device MAC address and pre-compute the FNV-1a hash basis
//   used for ESP-NOW message scrambling. Performing this calculation once
//   at startup avoids repeating it on every message transmission.
//
// Behavior:
//   1. Read WiFi STA MAC address from ESP32 hardware via esp_read_mac()
//      - Stored in global mac[6] array (binary)
//   2. Format MAC as 12-character hex string (no separators)
//      - Stored in masterData.masterID (e.g., "A1B2C3D4E5F6")
//   3. Pre-compute FNV-1a hash basis from masterID string:
//      - Initialize accumulator with FNV_OFFSET_BASIS
//      - XOR and multiply each of the 12 characters with FNV_PRIME
//      - Store result in global masterHashBasis (uint64_t)
//
// Why Pre-Compute the Hash Basis?
//   - masterID is fixed for the lifetime of the device (MAC never changes)
//   - FNV-1a over the 12-char ID is the same on every message
//   - Pre-computing saves repeated work in fnv1a64_scramble()
//   - fnv1a64_scramble() starts from masterHashBasis instead of
//     recalculating the MAC contribution from scratch each time
//
// FNV-1a Algorithm (partial):
//   Constants:
//   - FNV_OFFSET_BASIS = 0xcbf29ce484222325 (64-bit)
//   - FNV_PRIME        = 0x100000001b3 (64-bit)
//   
//   Per byte: hash ^= byte; hash *= FNV_PRIME;
//   
//   Input: 12 ASCII hex characters of masterID
//   Output: masterHashBasis — starting point for per-message scramble
//
// Use Case:
//   - System startup (called once from setup())
//   - Must be called before any ESP-NOW transmissions
//   - Must be called before setupESPNOW() uses masterHashBasis
//
// Called By:
//   - setup() - During system initialization
//
// Global Variables Modified:
//   mac[6]:            Device MAC address (binary, 6 bytes)
//   masterData.masterID: Device MAC as 12-char hex string (no separators)
//   masterHashBasis:   Pre-computed FNV-1a hash basis (uint64_t)
//
// Related Functions:
//   - fnv1a64_scramble() - Uses masterHashBasis to scramble seqNum
//   - setupESPNOW()      - Relies on masterData.masterID being set
//
// Post-Conditions:
//   - mac[] contains raw hardware MAC bytes
//   - masterData.masterID contains formatted MAC string
//   - masterHashBasis ready for use in fnv1a64_scramble()
//
// Notes:
//   - Uses ESP_MAC_WIFI_STA (STA MAC) not AP MAC
//   - MAC address is hardware-fixed and never changes at runtime
//   - masterID uses no separators (12 chars, not 17) for compactness
//   - FNV_PRIME and FNV_OFFSET_BASIS are standard 64-bit FNV-1a constants
//==============================================================================
void initMacIDs() {
    esp_read_mac(mac, ESP_MAC_WIFI_STA);     
    // 1. Create the string Avatar
    sprintf(masterData.masterID, "%02X%02X%02X%02X%02X%02X", 
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    DEBUG_PRINTF ("[INIT MAC IDs] Server MAC Universal Identifier: %s\n",masterData.masterID);
    // 2. Pre-calculate the ID's contribution to the scramble
    // This saves battery life by doing the heavy lifting only once!
    const uint64_t FNV_PRIME = 0x100000001b3;
    masterHashBasis = 0xcbf29ce484222325; // FNV_OFFSET_BASIS
    for (int i = 0; i < 12; i++) {
        masterHashBasis ^= (uint8_t)masterData.masterID[i];
        masterHashBasis *= FNV_PRIME;
    }
    
}
//+++54=========================================================================
//+++55=========================================================================
// updateEspNowInterface
//==============================================================================
// Purpose:
//   Register or re-register the ESP-NOW broadcast peer on the correct WiFi
//   interface (AP or STA) based on current WiFi mode. Ensures ESP-NOW
//   transmissions use the active interface after any WiFi mode change.
//
// Behavior:
//   1. Build peer configuration (peerInfo):
//      - Set peer address to broadcastAddress (FF:FF:FF:FF:FF:FF)
//      - Disable encryption (unencrypted broadcast)
//      - Set channel to ESPNOW_WIFI_CHANNEL (6)
//   2. Read current WiFi mode via esp_wifi_get_mode()
//   3. Select interface based on active mode:
//      - WIFI_MODE_AP or WIFI_MODE_APSTA → use WIFI_IF_AP
//      - Any other mode (STA only)       → use WIFI_IF_STA
//   4. Remove existing peer if already registered
//      - Prevents duplicate peer error on re-registration
//   5. Add peer with new configuration:
//      - Success: set isEspNowOK = true
//      - Failure: set isEspNowOK = false, log error
//
// Why Interface Selection Matters:
//   Problem:
//   - ESP-NOW peer must be bound to a specific WiFi interface
//   - If WiFi mode changes (AP → AP+STA), old interface binding
//     may become invalid or use wrong interface
//   - Transmitting on wrong interface causes silent failures
//   
//   Solution:
//   - Prefer WIFI_IF_AP whenever AP is running (AP or AP+STA mode)
//   - AP interface is always available (AP mode never disabled)
//   - Fall back to WIFI_IF_STA only if AP is not active
//   - Re-register peer after every WiFi mode change
//
// Why Remove Before Re-adding?
//   - esp_now_add_peer() fails if peer already exists
//   - Removing first allows clean re-registration
//   - Handles both first-time setup and interface updates
//   - No-op if peer doesn't exist (esp_now_is_peer_exist check)
//
// Use Case:
//   - Initial ESP-NOW setup (called by setupESPNOW())
//   - After WiFi mode change (AP → AP+STA or back)
//   - Recovery from ESP-NOW interface failure
//   - After wifiWatchdogTask() reconnects STA
//
// Called By:
//   - setupESPNOW() - During system initialization
//   - wifiWatchdogTask() or similar - After WiFi mode transitions
//
// Global Variables Modified:
//   isEspNowOK (bool): true if peer registered successfully,
//                      false if esp_now_add_peer() failed
//
// Global Variables Read:
//   broadcastAddress:      Target MAC (broadcast FF:FF:FF:FF:FF:FF)
//   ESPNOW_WIFI_CHANNEL:   Fixed channel (6)
//
// Related Functions:
//   - setupESPNOW()        - Calls this during initialization
//   - isEspNowAvailable()  - Reads isEspNowOK set here
//   - lockEspNowChannel()  - Ensures radio stays on channel 6
//
// Post-Conditions:
//   - broadcastAddress peer registered on correct interface
//   - isEspNowOK reflects registration success/failure
//   - Previous peer registration removed and replaced
//   - ESP-NOW ready for broadcast transmissions
//
// Notes:
//   - Encryption disabled (peerInfo.encrypt = false)
//   - Always prefers AP interface when available
//   - Channel hardcoded to ESPNOW_WIFI_CHANNEL (6)
//   - isEspNowOK must be checked by caller before transmitting
//   - Does not restart ESP-NOW stack — only re-registers peer
//==============================================================================
void updateEspNowInterface() {
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, broadcastAddress, 6);
    peerInfo.encrypt = false;
    
    wifi_mode_t mode;
    esp_wifi_get_mode(&mode);
    // Select the interface that is actually "Alive"
    peerInfo.ifidx = (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) ? WIFI_IF_AP : WIFI_IF_STA;
    peerInfo.channel = ESPNOW_WIFI_CHANNEL; 

    if (esp_now_is_peer_exist(broadcastAddress)) {
        esp_now_del_peer(broadcastAddress);
    }

    // Your final command with safety check
    if (esp_now_add_peer(&peerInfo) != ESP_OK) {
        DEBUG_PRINTLN(F("[ESPNOW] Interface Update Failed."));
        isEspNowOK = false;
    } else {
        isEspNowOK = true;
        DEBUG_PRINTF("[ESPNOW] Peer linked to %s\n", (peerInfo.ifidx == WIFI_IF_AP ? "AP" : "STA"));
    }
}
//---55=========================================================================
//+++56=========================================================================
//  getMessageTypeName
//==============================================================================
// Purpose:
//    Translates hex message identifiers into readable text for debugging.
// Behavior:
//    Returns a string literal based on the MSG type; returns "UNKNOWN" if no match.
//==============================================================================

const char* getMessageTypeName(uint8_t msgType) {
    switch (msgType) {
        case MSGTMP:  return "STATUS_TEMPERATURE";
        case MSGSTA:  return "STATUS_OK";
        case MSGREG:  return "STATUS_REGISTER";
        case MSGDREG: return "STATUS_DEREGISTER";
        case MSGNOK:  return "STATUS_ERROR";
        case MSGBAT:  return "STATUS_BATTERY";
        default:      return "STATUS_UNKNOWN";
    }
}
//---56=========================================================================
//+++57=========================================================================
// getSystemUptime
//==============================================================================
// Purpose:
//   Returns the system uptime as a human-readable formatted string,
//   calculated from the Arduino millis() counter.
//
// Parameters: None
//
// Returns:
//   String - Formatted uptime string. Examples:
//     "2d 4h 13m 7s"   (days > 0)
//     "4h 13m 7s"      (hours > 0, no days)
//     "13m 7s"         (under one hour)
//
// Operation:
//   1. Convert millis() to total elapsed seconds
//   2. Extract days, hours, minutes, seconds via integer division
//   3. Build output string with conditional leading fields:
//      - Days shown only if days > 0
//      - Hours shown only if hours > 0 OR days > 0
//      - Minutes and seconds always shown
//
// Notes:
//   - millis() overflows after ~49.7 days — uptime will reset to 0
//     at that point without any overflow detection
//   - No padding on any field (e.g. "5m 3s" not "05m 03s")
//   - Called by system status pages and diagnostic output
//==============================================================================
String getSystemUptime() {
    unsigned long now = millis() / 1000; // Convert to seconds
    int days = now / 86400;
    int hours = (now % 86400) / 3600;
    int mins = (now % 3600) / 60;
    int secs = now % 60;

    String uptime = "";
    if (days > 0) uptime += String(days) + "d ";
    if (hours > 0 || days > 0) uptime += String(hours) + "h ";
    uptime += String(mins) + "m " + String(secs) + "s";
    
    return uptime;
}
//---57=========================================================================

////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////
//                         SETUP and LOOP FUNCTIONS
//==============================================================================
// setup
//==============================================================================
// Purpose:
//   Arduino setup function - initializes all system components and starts
//   services. Runs once at power-up before entering main loop().
//
// Parameters: None
// Returns:    void
//
// Initialization Sequence:
//   0. Serial and Version Validation:
//      - Start Serial at 115200 baud
//      - Delay 2 seconds for serial stability
//      - Call validateVersion() (factory reset if version mismatch)
//   
//   1. Hardware Initialization:
//      - Initialize I2C bus (Wire.begin with SDA_PIN, SCL_PIN)
//      - Initialize GPIO (LED and button via init_gpio)
//      - Initialize RTC (setupRTC, checks DS3231 presence)
//   
//   2. Load Configuration from NVS:
//      - Call loadNVS() to populate config, units, masters, scheduleRAM
//      - Call loadSeqNum() to restore ESP-NOW sequence counter
//   
//   3. Time Synchronization:
//      - Call applyTimezone() to configure TZ environment variable
//      - NOTE: syncEspFromRtc() should be called here but is missing
//   
//   4. Create Core 1 Tasks (UI and scheduling):
//      - schedulerTask (priority 3, 4096 stack)
//      - buttonTask (priority 2, 2048 stack)
//      - ledTask (priority 1, 2048 stack)
//      - Delay 100ms for task startup
//   
//   5. WiFi Configuration:
//      - Call setupWiFi() (starts AP, optionally connects STA)
//   
//   6. Create Core 0 Task (network monitoring):
//      - wifiWatchdogTask (priority 2, 4096 stack)
//      - Delay 100ms for task startup
//   
//   7. NTP Configuration:
//      - Call configTime(0, 0, "pool.ntp.org") for NTP sync
//      - Call applyTimezone() again to ensure TZ applied
//   
//   8. ESP-NOW Initialization:
//      - Call initMacIDs() to read MAC and pre-compute hash basis
//   
//   9. mDNS and MQTT (STA mode only):
//      - If config.wifiMode == "STA":
//          - Start mDNS responder with config.mdnsName
//          - Call setupMQTT() to configure broker connection
//          - Create mqttTask (priority 1, 4096 stack, Core 0)
//   
//   10. ESP-NOW Setup:
//       - Call setupESPNOW() to initialize ESP-NOW and register broadcast peer
//   
//   11. Web Server Routes:
//       - Register all HTTP GET and POST handlers:
//           GET:  /, /styles.css, /units, /manage, /schedule, /masters,
//                 /register, /config, /control, /restart, /logout,
//                 /denied, /unitsJSON, /mastersJSON, /viewGroup
//           POST: /saveSchedule, /update_reg, /saveConfig, /saveMasters,
//                 /clearAllMasters, /force_login
//       - Register 404 handler (handleNotFound)
//       - Start HTTP server via server.begin()
//   
//   12. RTC Temperature Task (last):
//       - Create rtcTemperatureTask (priority 1, 4096 stack, Core 1)
//   
//   13. System Health Check:
//       - Call isEspNowAvailable() to update isEspNowActive flag
//       - Call isSystemHealthy() (return value not used)
//
// Task Distribution:
//   Core 1 (Application):
//   - schedulerTask (priority 3) - automation scheduling
//   - buttonTask (priority 2)    - factory reset detection
//   - ledTask (priority 1)        - status LED control
//   - rtcTemperatureTask (priority 1) - RTC sensor monitoring
//   
//   Core 0 (Network):
//   - wifiWatchdogTask (priority 2) - WiFi reconnection and NTP sync
//   - mqttTask (priority 1)         - MQTT broker connection (STA only)
//
// Conditional Features:
//   - mDNS: Only in STA mode
//   - MQTT: Only in STA mode
//   - ESP-NOW: Always enabled
//
// Notes:
//   - Version mismatch triggers automatic factory reset via validateVersion()
//   - initNVS() commented out (factory defaults not overwritten)
//   - dumpFullSystemState() commented out (diagnostic disabled)
//   - dumpRTCtoSerial() commented out (RTC register dump disabled)
//   - Missing syncEspFromRtc() call — system clock not synced from RTC
//   - isSystemHealthy() called but return value not used
//==============================================================================
void setup() {
  Serial.begin(115200);
  vTaskDelay(pdMS_TO_TICKS(2000));         
  validateVersion();
  Wire.begin(SDA_PIN, SCL_PIN);                       
  init_gpio();                                         
  setupRTC (); 
  //formatNVSUnconditionally();
  //initNVS();                           
  loadNVS();                               
  loadSeqNum();
  dumpFullSystemState();                            
  applyTimezone();                         
  //dumpRTCtoSerial();

  //0.  Start non‑RTC tasks
  xTaskCreatePinnedToCore(schedulerTask, "Scheduler", 4096, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(buttonTask,    "Button",    2048, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(ledTask,       "LED",       2048, NULL, 1, NULL, 1);
  vTaskDelay(pdMS_TO_TICKS(100));
  //1. Start Wifi
  setupWiFi(); 
  //2.  Start watchdog BEFORE RTC temp task  
  xTaskCreatePinnedToCore(wifiWatchdogTask, "WiFiWatch", 4096, NULL, 2, NULL, 0); 
  vTaskDelay(pdMS_TO_TICKS(100));
  //3. Configure NTP
  configTime(0, 0, "pool.ntp.org");        
  applyTimezone(); 
  //4. Configure MasterID and basic Scramble 
  initMacIDs ();   
  //5. Configure mDNS               
  if (config.wifiMode == "STA") {
    if (!MDNS.begin(config.mdnsName.c_str())) {
      DEBUG_PRINTLN("[SETUP MAIN] Error starting mDNS");
    } else {
      DEBUG_PRINTF("[SETUP MAIN] mDNS responder started: http://%s.local\n", config.mdnsName.c_str());
    }    
    //6. Configure MQTT                        
    setupMQTT();  
    xTaskCreatePinnedToCore(mqttTask,         "MQTT",      4096, NULL, 1, NULL, 0);                       
  }
  //7. Configure ESP NOW
  setupESPNOW(); 
  //8. Configure WEB Server
  server.on("/styles.css", HTTP_GET, []() {
    server.send_P(200, "text/css", CSS_STYLES);
  });
  server.on("/restart", HTTP_GET, handleRestart);
  server.on("/", HTTP_GET, []() {
      handleSystem();
  });
  server.on("/units",      HTTP_GET, handleUnits);
  server.on("/manage",      HTTP_GET, handleManage);
  server.on("/schedule",    HTTP_GET, handleScheduler);
  server.on("/masters", HTTP_GET, handleMastersManager);
  server.on("/register",    HTTP_GET, handleRegisterPage);
  server.on("/config",      HTTP_GET, handleConfig);
  server.on("/control",        HTTP_GET,  handleControl);        
  server.on("/saveSchedule",   HTTP_POST, handleSaveSchedule);   
  server.on("/update_reg",     HTTP_POST, handleUpdateReg);      
  server.on("/saveConfig",     HTTP_POST, handleSaveConfig);     
  server.on("/saveMasters",    HTTP_POST, handleSaveMasters);    
  server.on("/logout",         HTTP_GET,  handleLogout);         
  server.on("/clearAllMasters",HTTP_POST, []() {
      if(!isAuthenticated()) return;
      resetAllMasters();
      server.send(200, "text/plain", "OK");
  });
  server.on("/unitsJSON",  HTTP_GET, handleUnitsJSON);         
  server.on("/mastersJSON", HTTP_GET, handleMastersJSON);        
  server.onNotFound(handleNotFound);
  server.on("/denied", handleDenied);  
  server.on("/force_login", HTTP_POST, handleForceLogin);    
  server.on("/viewGroup", HTTP_GET, handleViewGroup);  
  server.on("/revision", handleRevision);                     
  server.begin();
  DEBUG_PRINTLN(F("[SETUP MAIN] Server started and routes registered."));
  
  // 9.start RTC temperature task — LAST
  xTaskCreatePinnedToCore(rtcTemperatureTask, "RTC Temp Task", 4096, NULL, 1, NULL, 1);

  //10. Check System
  isEspNowAvailable();
  isSystemHealthy();
}
//==============================================================================
// loop
//==============================================================================
// Purpose:
//   Arduino main loop function - handles incoming HTTP requests for the web
//   interface. Runs continuously after setup() completes.
//
// Parameters: None
// Returns:    Never returns (infinite loop)
//
// Operation:
//   - Call server.handleClient() to process pending HTTP requests
//   - Repeat indefinitely
//
// Web Server Processing:
//   - Checks for new client connections
//   - Parses HTTP requests (GET/POST)
//   - Dispatches to registered route handlers
//   - Sends HTTP responses
//   - Manages connection state
//
// Task Distribution:
//   All other system functionality runs in FreeRTOS tasks on both cores:
//   - Core 1: schedulerTask, buttonTask, ledTask, rtcTemperatureTask
//   - Core 0: wifiWatchdogTask, mqttTask
//   
//   This loop handles ONLY web server requests.
//
// Performance:
//   - Non-blocking operation
//   - Returns quickly if no pending requests
//   - No explicit delays (handled by FreeRTOS scheduler)
//
// Notes:
//   - Minimal implementation — all logic delegated to FreeRTOS tasks
//   - Web server uses polling model (not interrupt-driven)
//   - loop() typically runs on Core 1 by default (Arduino framework)
//==============================================================================
void loop() {
  server.handleClient();  
}
////////////////////////////////////////////////////////////////////////////////
