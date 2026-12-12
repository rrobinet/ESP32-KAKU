/*
================================================================================
ESP32-S3 MASTER CONTROLLER - WIRELESS LIGHTING CONTROL SYSTEM
================================================================================
Description: Battery-powered master controller for wireless lighting system
             Supports 16 individual units (4 groups of 4) plus group control
             Features deep sleep power management and ESP-NOW communication
Security Model:
             Sequence number scrambling prevents replay attacks
             MAC address binding ensures device authenticity  
             Sliding window validation prevents out-of-order acceptance
             Raw sequence decoding for initial validation             
Hardware:    ESP32-S3 microcontroller
Software:    Arduino IDE version 1.8.19
             ESP32 Board Manager Version 3.3.0
Protocol:    ESP-NOW peer-to-peer wireless communication
Power:       Deep sleep with RTC wake-up for battery operation
UI:          Physical buttons with LED feedback and dimming control
             LED for command acknowledgement 
             
Author:      Robert Vandenberghe assisted by AI


Version:     2.0  
    Date:    12/02/2026   
             1. Message structure and scramble decoding modification  from V1 !!! Incompatible with Verion 1  
Version:     2.1  
    Date:    24/02/2026   
             1. Suppress External/Internal Pull up and Power sleep options  
             2. Supress VBus checking  
             3. Add battery voltage check  
             4. Add Brodcast status upade for battery low    
Version:     2.2  
    Date:    26/02/2026   
             1. Improved Structure and description      
             2. Modify the espnow_update_message with typedef struct __attribute__((packed))
Version:     2.3  
    Date:    21/03/2026   
             1. Improved Structure deep sleep power consumption !WiFI, UART and JTAG)  
Version:     2.4  
    Date:    04/06/2026  
             1. Suppress usage of bat_critical, only bat_low is used  
             2. Add return on battery sanity check step 7                                     
================================================================================
*/
