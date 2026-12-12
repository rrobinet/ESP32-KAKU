/*
================================================================================
ESP32-C3 SLAVE RECEIVER - WIRELESS LIGHTING CONTROL SYSTEM
================================================================================
Description:
      This firmware implements a wireless relay controller that receives commands
      via ESP-NOW protocol with advanced security features including:  
Core Features:
        Multi-master support (up to 10 masters, 10 units each)
        Anti-replay protection using FNV-1a hash scrambling
        Three operating modes: OPERATIONAL, CONFIGURATION, RESET
        EEPROM persistence for master/unit configurations
        Visual feedback via LED patterns
        Button-controlled state management
        Optional dimming support 
Security Model:
        Sequence number scrambling prevents replay attacks
        MAC address binding ensures device authenticity  
        Sliding window validation prevents out-of-order acceptance
        Raw sequence decoding for initial validation
Hardware requirements:
        ESP32-C3 module
        Button on GPIO 0 (with internal pullup)
        LED on GPIO 1 (active LOW)
        Relay on GPIO 3 (HIGH = ON)
Software:
        Arduino IDE version 1.8.19
        ESP32 Board Manager Version 3.3.0
Protocol:
        ESP-NOW peer-to-peer wireless communication
User Interface:
        Physical button for Master adress learning and reset
        LED for command acknowledement
Author: Robert Vandenberghe assisted by AI

Version 2.0
       Date:   24-12-2025
       Notes:   1. Add status update message
                2. Modify broadcastUpdateStatus to send 3 * 1sec times messages
Version 2.1
       Date:   06-01-2026
       Notes:   1. Calculate scramble sequence on maserID field and not on Master MAC
                2. Change the receive message data structure to accomodate with the Master AP Mode
Version 2.2
       Date:   24-02-2026
       Notes:   1. For factory reset broadcast unconditional deregistrtation
                2. Change the receive message data structure to accomodate with the Master AP Mode
Version 2.3
       Date:   27-02-2026
       Notes:   1. Improve script documentation
       Date:   16-03-2026
       Notes:   1. Modify dergistarion Master per unit rather thand remove it 
Version 2.4
       Date:   06-04-2026
       Notes:   1.invert  ackMasterConfig   add broadacstupdate to  include he LED a relay timing before sending the brodacast        
                2. Correct the handleConfigError timing 
Version 2.5
       Date:   04-06-2026 
       Notes:   1. Change sendBroadDelay to 100ms
                2. Move onReciveOnDataRecv frame memcpy aftre the length test to avoid memory overflow
                      
================================================================================
*/ 
