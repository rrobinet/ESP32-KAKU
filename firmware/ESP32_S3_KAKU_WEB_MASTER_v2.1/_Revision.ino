const char REVISION_INFO[] PROGMEM = R"=====(
 * ESP32 KALU WEB Controller
 * 
 * Wireless control system for up to 16 remote relay units using ESP-NOW protocol.
 * Features automated scheduling, web-based management, MQTT integration, and 
 * multi-controller support with real-time clock synchronization.
 * 
 * Key Features:
 * - ESP-NOW communication for reliable slave device control (channel 6)
 * - Web interface with authentication and session management
 * - Weekly scheduler: 4 events per day per unit across 7 days
 * - Auto-discovery of up to 5 master controllers
 * - DS3231 RTC with NTP sync for accurate timekeeping
 * - MQTT status publishing with auto-reconnect
 * - Dual WiFi modes: AP (standalone) or STA (router-connected)
 * - Persistent configuration and schedules in NVS
 * - Anti-replay protection with scrambled sequence numbers
 * - Health monitoring and dead unit detection
 * 
 * Software:
 *  - Arduino IDE 1.8.19
 *  - ESP32 Board Manager Version 3.3.0
 *  - PubSubClient Version 2.8  
 *  - RTClib Version 2.1.4  
 *  - Adafruit_BusIO Version 1.17.4
 * 
 * Hardware:
 * - ESP32 microcontroller (dual-core FreeRTOS tasks)
 * - DS3231 RTC module on I2C (SDA:GPIO8, SCL:GPIO9)
 * - Status LED on GPIO2, Reset button on GPIO1
 * 
 * Web Pages:
 * - System: system status dashboard
 * - Config: WiFi, MQTT, timezone, unit names
 * - Register: pair/unpair slave devices
 * - Scheduler: weekly automation programming
 * - Units: real-time status monitoring
 * - Group: display slave IDs part of the controller group
 * - Controllers:  discovered controllers dispaly
 * - Manage: manual unit control
 * - Reset: warm reset of the controller
 * - Logout: Web interface logout
 * 
  Author:      Robert Vandenberghe assisted by AI (copilot + claude + gemini)

  Version: 2.0  
      Date: 23/03/2026   
      Note: 1. Initial release (based on ESP_S3_WEB_SCHEDULER_23) 
  Version: 2.1  
      Date: 11/04/2026   
      Note: 1. Complete review of the Registartion Process for units and group
            2. Add System Uptime
            3. Add Revision page from the footer   

)=====";
