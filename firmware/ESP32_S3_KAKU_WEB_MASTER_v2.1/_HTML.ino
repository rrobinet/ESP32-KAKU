//+++A=================================================================
// HTML: HEADER
//=====================================================================
const char HEADER_TEMPLATE[] PROGMEM = R"=====(
<!DOCTYPE html>
<html>
<head>
    <meta charset='UTF-8'>
    <meta name='viewport' content='width=device-width, initial-scale=1.0'>
    <title>%TIT%</title>
    <link rel='stylesheet' href='/styles.css'>
</head>
<body>
<header>
    <h1>%TIT%</h1>
    <div class='time-display'>%TIM%</div>
</header>
%AUT%
)=====";
//~~~~~~~~~~buildHeader~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildHeader(const String &titleText) {
    time_t nowSec = time(nullptr);
    struct tm tmNow;
    localtime_r(&nowSec, &tmNow);

    char buf[64];
    strftime(buf, sizeof(buf), "%A %d %B %Y %H:%M:%S", &tmNow);

    String html = FPSTR(HEADER_TEMPLATE);
    
    // Replace Title
    replacePlaceholder(html, "%TIT%", titleText);

    // Build Time Display
    String timeHtml;
    if (nowSec < 1000000000L) {
        timeHtml = "<span class='time-error'>⚠️ Time Not Synced: " + String(buf) + "</span>";
    } else {
        timeHtml = "<span class='time-ok'>🕒 " + String(buf) + "</span>";
    }
    replacePlaceholder(html, "%TIM%", timeHtml);

    // Build Navigation Bar (Auth only)
    if (isAuthenticated()) {
        bool masterBatWarning = false;
        for (int i = 0; i < maxMasters; i++) {
            if (masters[i].state == "Battery Low") {
                masterBatWarning = true;
                break;
            }
        }

        String bar;
        bar.reserve(1200); // Pre-allocate to prevent fragmentation

        bar =  F("<div class='systembar'>");
        bar += F("<a href='/'>System</a>");
        bar += F("<a href='/config'>Configure</a>");
        bar += F("<a href='/register'>Register</a>");
        bar += F("<a href='/schedule'>Schedule</a>");
        bar += F("<a href='/units'>Units</a>");
        bar += F("<a href='/viewGroup'>Group</a>");
        bar += F("<a href='/masters'>");
        
        if (masterBatWarning) bar += F("<span class='warn-icon'>⚠</span>");
        
        bar += F("Controllers</a>");
        bar += F("<a href='/manage'>Manage</a>");
        
        // Reset Link triggering the local JS function
        bar += F("<a href='#' onclick='confirmReset(); return false;' class='reset-link' style='color:#ff4d4d; font-weight:bold;'>Reset</a>");
        
        bar += F("<a href='/logout' class='logout-link'>Logout</a>");
        bar += F("</div>");

        // Inject JavaScript Safety Popup
        bar += F("<script>");
        bar += F("function confirmReset(){");
        bar += F("  if(confirm('⚠️ WARNING: This will perform a Warm Reset.\\n\\nAll active processes will restart. Continue?')){");
        bar += F("    window.location.href='/restart';");
        bar += F("  }");
        bar += F("}");
        bar += F("</script>");
                 
        replacePlaceholder(html, "%AUT%", bar);
    } else {
        replacePlaceholder(html, "%AUT%", "");
    }

    return html;
}
//---A=================================================================
//+++B=================================================================
// HTML: FOOTER
//=====================================================================
const char FOOTER_TEMPLATE[] PROGMEM = R"=====(
<footer class='footer' style='text-align:center; font-size:0.8em; margin-top:20px; padding:10px; color:#666;'>
    Copyright: House Automation Version - %VE% - From %BD% %BT% 
    <br>
    <a href='/revision' style='color:#007bff; text-decoration:none;'>[ View Build Details & Revision History ]</a>
</footer>
</body>
</html>
)=====";
//~~~~~~~~~~buildFooter~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildFooter() {
    String html = FPSTR(FOOTER_TEMPLATE);

    replacePlaceholder(html, "%VE%", CURRENT_VERSION);
    replacePlaceholder(html, "%BD%", __DATE__);
    replacePlaceholder(html, "%BT%", __TIME__);
    return html;
}
//---B=================================================================
//+++C=================================================================
// HTML: ESCAPE
//=====================================================================
String htmlEscape(const String& input) {
  String out;
  out.reserve(input.length() + 8); 
  for (size_t i = 0; i < input.length(); i++) {
    char c = input[i];
    switch (c) {
      case '&':  out += F("&amp;");  break;
      case '<':  out += F("&lt;");   break;
      case '>':  out += F("&gt;");   break;
      case '"':  out += F("&quot;"); break;
      case '\'': out += F("&#39;");  break;
      default:   out += c; break;
    }
  }
  return out;
}
//---C=================================================================
//+++D=================================================================
// HTML: SYSTEM  
//=====================================================================
const char SYSTEM_PAGE_TEMPLATE[] PROGMEM = R"=====(
<div class='config-layout'>
  <div class='config-options' style='width: 450px;'>
    %WA%
    <h3 style='margin-bottom:15px; text-align:center;'>System Information</h3>
    <div style='display: grid; grid-template-columns: 1fr 1fr; gap: 10px; text-align: left; font-family: sans-serif; font-size: 0.9em;'>
      <div><b>Name:</b> %MD%</div>
      <div><b>IP:</b> %IP%</div>
      <div><b>CntlrID:</b> %MA%</div>
      <div><b>Mode:</b> %MO%</div>
      <div><b>Channel:</b> %CH%</div>
      <div><b>ESP-NOW:</b> %ES%</div>     
      <div><b>Scheduler:</b> %SC%</div> 
      <div><b>Internet:</b> %NE%</div>
      <div><b>RTC:</b> %RT%</div>   
      <div><b>Clock:</b> %CL%</div>  
      <div><b>Last Sync:</b> %SY%</div>
      <div><b>Temp:</b> %TE%</div>
      <div><b>MQTT:</b> %MQ%</div>
      <div><b>Uptime:</b> %UP%</div>
    </div>
  </div>
</div>

<script>
  // Reloads the entire page every 10 seconds using your existing handleSystem()
  setTimeout(function(){
     location.reload();
  }, 10000);
</script>
)=====";
//~~~~~~~~~~buildSystemPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildSystemPage() {
    String html;
    html.reserve(2000);  
    String systemBody = FPSTR(SYSTEM_PAGE_TEMPLATE);
    String warningBox = "";
    if (staFailedFlag) {
        warningBox  = F("<div class='warn-box warn-error'>");
        warningBox += F("<strong>⚠️ UNABLE TO CONNECT TO WiFi NETWORK</strong><br>");
        warningBox += F("Check Local Router connection or configuration parameters");
        warningBox += F("</div>");
    } else if (channelMismatchFlag) {
        warningBox  = F("<div class='warn-box warn-error'>");
        warningBox += F("<strong>⚠️ WiFi CHANNEL MISMATCH</strong><br>");
        warningBox += F("Router Channel: <b>");
        warningBox += WiFi.channel();
        warningBox += F("</b> | Expected: <b>");
        warningBox += ESPNOW_WIFI_CHANNEL;
        warningBox += F("</b><br>Switch communication disabled.");
        warningBox += F("</div>");
    } else if (config.wifiMode == "AP") {
        warningBox  = F("<div class='warn-box warn-warn'>");
        warningBox += F("<strong>⚠️ STANDALONE ACCESS POINT MODE</strong><br>");
        warningBox += F("Connect to local WiFi network in Configuration.");
        warningBox += F("</div>");
    }
    String netStatus = globalInternetStatus 
        ? F("<span class='state-on'>● ONLINE</span>") 
        : F("<span class='state-off'>● OFFLINE</span>");
    String mqttStatus;
    if (config.wifiMode != "STA" || (config.mqttDNS.isEmpty() && config.mqttIP.isEmpty())) {
        mqttStatus = F("<span class='state-disable'>● DISABLED</span>");
    } else if (mqttConnectedFlag) {
        mqttStatus = F("<span class='state-on'>● CONNECTED</span>");
    } else {
        mqttStatus = F("<span class='state-off'>● DISCONNECTED</span>");
    }
    String espNowStatus = (isEspNowActive) 
        ? F("<span class='state-on'>● ACTIVE</span>") 
        : F("<span class='state-off'>● INACTIVE</span>");
    String RTCStatus;
        if (!isRTCpresent) {
          RTCStatus = F("<span class='state-disable'>● NOT PRESENT</span>");
        }
        else if (isRTCavailable) {
            RTCStatus = F("<span class='state-on'>● OPERATIONAL</span>");
        }
        else {
            RTCStatus = F("<span class='state-off'>● ERROR</span>");
        }
    String ClkStatus = (isClockSynced) 
        ? F("<span class='state-on'>● SYNCHRONIZED</span>") 
        : F("<span class='state-off'>● NOT SYNCED</span>");    
    String schedulerStatus = (isSchedulerRunning) 
        ? F("<span class='state-on'>● RUNNING</span>") 
        : F("<span class='state-off'>● STOPPED</span>");   
    replacePlaceholder(systemBody, "%WA%", warningBox);
    replacePlaceholder(systemBody, "%MA%", masterData.masterID);
    replacePlaceholder(systemBody, "%RT%", RTCStatus);
    replacePlaceholder(systemBody, "%CL%", ClkStatus);
    replacePlaceholder(systemBody, "%TE%", String(rtcTemperature, 1) + "&deg;C");
    replacePlaceholder(systemBody, "%IP%", ipString);
    replacePlaceholder(systemBody, "%NE%", netStatus);
    replacePlaceholder(systemBody, "%MD%", htmlEscape(config.mdnsName));
    replacePlaceholder(systemBody, "%MQ%", mqttStatus);
    replacePlaceholder(systemBody, "%ES%", espNowStatus);
    replacePlaceholder(systemBody, "%SY%", lastSyncTime);
    replacePlaceholder(systemBody, "%CH%", String(WiFi.channel()));
    replacePlaceholder(systemBody, "%MO%", config.wifiMode);
    replacePlaceholder(systemBody, "%SC%", schedulerStatus);
    replacePlaceholder(systemBody, "%UP%", getSystemUptime()); 
    html = buildHeader(F("House Remote Power Management System"));
    html += systemBody;
    html += buildFooter();
    return html;
}
//~~~~~~~~~~handleSystem~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleSystem() {
  if (!isAuthenticated()) return;
  String html = buildSystemPage();
  server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
  server.sendHeader("Pragma", "no-cache");
  server.sendHeader("Expires", "0");
  server.send(200, "text/html", html);
}
//---D=================================================================
//+++E=================================================================
// HTML: CONFIGURATION  
//=====================================================================
//~~~~~~~~~~CONFIG_PAGE_TEMPLATE~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
const char CONFIG_PAGE_TEMPLATE[] PROGMEM = R"=====(
%STATUS_BOX%
<form action='/saveConfig' method='POST'>
  <div class='config-layout'>
    <!-- LEFT COLUMN -->
    <div class='config-options'>
      <h3>System Settings</h3>
      <!-- Timezone -->
      <label>This Server: Region/Timezone</label>
      <select name='tzRegion' required>%TZ_OPTIONS%</select>
      <small class='hint'>Select your region/timezone</small>
      <!-- mDNS server hostname-->
      <label>This Server: Local Hostname</label>
      <input type='text' name='mdnsName' maxlength='%MAX_WEB_NAME_LEN%' value='%WEB_NAME_VAL%' required>
      <small class='hint'>Example: house_scheduler (Max %MAX_WEB_NAME_LEN% characters)</small>
      <!-- Server Host User -->
      <label>This Server: User Name</label>
      <input type='text' name='webUser' maxlength='%MAX_WEB_USER_LEN%' value='%WEB_USER_VAL%' required>
      <small class='hint'>Max %MAX_WEB_USER_LEN% characters</small>
      <!-- Server Host Password -->
      <label>This Server: User Password</label>
      <input type='text' name='webPass' maxlength='%MAX_WEB_PASS_LEN%' value='%WEB_PASS_VAL%' required>
      <small class='hint'>Max %MAX_WEB_PASS_LEN% characters</small>    
      <!-- AP SSID (fixed) -->
      <label>This Server: Standalone SSID</label>
      <input type='text' value='%APSSID_VAL%' readonly style='background:#eee;'>
      <small class='hint'>Fixed SSID, cannot be changed</small>
      <!-- AP Password (fixed) -->
      <label>This Server: Standalone SSID Password</label>
      <input type='text' value='%APPASS_VAL%' readonly style='background:#eee;'>
      <small class='hint'>Fixed password, cannot be changed</small>
      <!-- STA SSID -->
      <label>Local WiFi: Router SSID</label>
      <input type='text' name='staSSID' maxlength='%MAX_SSID_LEN%' value='%SSID_VAL%'>
      <small class='hint'>Max %MAX_SSID_LEN% SSID characters</small>
      <!-- STA SSID Password-->
      <label>Local WiFi: Router SSID Password:</label>
      <input type='password' name='staPass' maxlength='%MAX_SSID_PASS_LEN%' value='%STAPASS_VAL%'>
      <small class='hint'>Max %MAX_SSID_PASS_LEN% SSID characters</small>
      <!-- RTC Temperature Offset -->
      <label>RTC Temperature Offset (°C)</label>
      <input type='number' step='0.25' name='rtcTempOffset' value='%RTC_TEMP_OFFSET%' required>
      <small class='hint'>Positive or negative correction applied to temperature</small>
      <!-- MQTT Hostname-->
      <label>MQTT Broker: DNS Hostname</label>
      <input type='text' name='mqttDNS' maxlength='%MAX_MQTT_DNS_LEN%' value='%MQTT_DNS_VAL%'>
      <small class='hint'>Example: broker.hivemq.com (Max %MAX_MQTT_DNS_LEN% chars, optional)</small>
      <!-- MQTT IP-->
      <label>MQTT Broker: IP Address</label>
      <input type='text' name='mqttIP' maxlength='%MAX_MQTT_IP_LEN%' value='%MQTT_IP_VAL%'>
      <small class='hint'>Format: xxx.xxx.xxx.xxx (Max %MAX_MQTT_IP_LEN% chars, optional)</small>
      <!-- MQTT USER-->  
      <label>MQTT Broker: User Name</label>
      <input type='text' name='mqttUser' maxlength='%MAX_MQTT_USER_LEN%' value='%MQTT_USER_VAL%'>
      <small class='hint'>Max %MAX_MQTT_USER_LEN% characters (optional)</small>
      <!-- MQTT Password-->
      <label>MQTT Broker: User Password</label>
      <input type='text' name='mqttPass' maxlength='%MAX_MQTT_PASS_LEN%' value='%MQTT_PASS_VAL%'>
      <small class='hint'>Max %MAX_MQTT_PASS_LEN% characters (optional)</small>
      <!-- MQTT Topic-->
      <label>MQTT Broker: Publish Topic</label>
      <input type='text' name='mqttTopic' maxlength='%MAX_MQTT_TOPIC_LEN%' value='%MQTT_TOPIC_VAL%'>
      <small class='hint'>Max %MAX_MQTT_TOPIC_LEN% characters (optional)</small>
     </div>
    <!-- RIGHT COLUMN -->
    <div class='config-units'>
      <h3 style='margin-bottom: 10px;'>Unit Labels</h3>
      <table>
        <tr>
          <th>ID</th>
          <th>Name<br><small>Max %MAX_UNIT_NAME_LEN% chars</small></th>
        </tr>
        %UNIT_ROWS%
      </table>
    </div>
  </div>
  <div class='save-button'>
    <input type='submit' value='Save Configuration'>
  </div>
</form>
)=====";
//~~~~~~~~~~buildConfigPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildConfigPage(String statusMessage, String statusType) {
    String html;
    html.reserve(4000); 
    String statusBox = "";
    if (statusMessage.length() > 0) {
        statusBox = "<div class='" + statusType + "'><b>" + htmlEscape(statusMessage) + "</b></div><br>";
    }
    String body = FPSTR(CONFIG_PAGE_TEMPLATE);
    replacePlaceholder(body, "%STATUS_BOX%", statusBox);
    replacePlaceholder(body, "%TZ_OPTIONS%", buildTimezoneOptions());
    replacePlaceholder(body, "%MAX_WEB_NAME_LEN%", String(MAX_WEB_NAME_LEN));
    replacePlaceholder(body, "%WEB_NAME_VAL%", htmlEscape(config.mdnsName));
    replacePlaceholder(body, "%MAX_SSID_LEN%", String(MAX_SSID_LEN));
    replacePlaceholder(body, "%APSSID_VAL%",   htmlEscape(config.apSSID));
    replacePlaceholder(body, "%APPASS_VAL%" , htmlEscape(config.apPass));
    replacePlaceholder(body, "%SSID_VAL%", htmlEscape(config.staSSID));
    replacePlaceholder(body, "%MAX_SSID_PASS_LEN%", String(MAX_SSID_PASS_LEN));
    replacePlaceholder(body, "%STAPASS_VAL%", htmlEscape(config.staPass));
    replacePlaceholder(body, "%MAX_WEB_USER_LEN%", String(MAX_WEB_USER_LEN));
    replacePlaceholder(body, "%WEB_USER_VAL%", htmlEscape(config.webUser));
    replacePlaceholder(body, "%MAX_WEB_PASS_LEN%", String(MAX_WEB_PASS_LEN));
    replacePlaceholder(body, "%WEB_PASS_VAL%", htmlEscape(config.webPass));
    replacePlaceholder(body, "%MAX_MQTT_TOPIC_LEN%", String(MAX_MQTT_TOPIC_LEN));
    replacePlaceholder(body, "%MQTT_TOPIC_VAL%", htmlEscape(config.mqttTopic));
    replacePlaceholder(body, "%MAX_MQTT_USER_LEN%", String(MAX_MQTT_USER_LEN));
    replacePlaceholder(body, "%MQTT_USER_VAL%", htmlEscape(config.mqttUser));
    replacePlaceholder(body, "%MAX_MQTT_PASS_LEN%", String(MAX_MQTT_PASS_LEN));
    replacePlaceholder(body, "%MQTT_PASS_VAL%", htmlEscape(config.mqttPass));
    replacePlaceholder(body, "%MAX_MQTT_DNS_LEN%", String(MAX_MQTT_DNS_LEN));
    replacePlaceholder(body, "%MQTT_DNS_VAL%", htmlEscape(config.mqttDNS));
    replacePlaceholder(body, "%MAX_MQTT_IP_LEN%", String(MAX_MQTT_IP_LEN));
    replacePlaceholder(body, "%MQTT_IP_VAL%", htmlEscape(config.mqttIP));
    replacePlaceholder(body, "%MAX_UNIT_NAME_LEN%", String(MAX_UNIT_NAME_LEN));
    replacePlaceholder(body, "%UNIT_ROWS%", buildUnitRows());
    replacePlaceholder(body, "%RTC_TEMP_OFFSET%", String(config.rtcTempOffset, 2));
    return buildHeader("Configuration") + body + buildFooter();
}
//~~~~~~~~~~handleConfig~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleConfig() {
  if (!isAuthenticated()) return;
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", buildConfigPage("", ""));
}
//~~~~~~~~~~handleSaveConfig~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleSaveConfig() {
    if (!isAuthenticated()) return;

    bool rebootRequiredNow = false;

    // 1. Detect changes that require a system reboot
    if (server.arg("tzRegion")  != config.tzRegion)  rebootRequiredNow = true;
    if (server.arg("mdnsName")  != config.mdnsName)  rebootRequiredNow = true;
    if (server.arg("staSSID")   != config.staSSID)   rebootRequiredNow = true;
    if (server.arg("staPass")   != config.staPass)   rebootRequiredNow = true;
    if (server.arg("webUser")   != config.webUser)   rebootRequiredNow = true;
    if (server.arg("webPass")   != config.webPass)   rebootRequiredNow = true;
    if (server.arg("mqttTopic") != config.mqttTopic) rebootRequiredNow = true;
    if (server.arg("mqttUser")  != config.mqttUser)  rebootRequiredNow = true;
    if (server.arg("mqttPass")  != config.mqttPass)  rebootRequiredNow = true;
    if (server.arg("mqttDNS")   != config.mqttDNS)   rebootRequiredNow = true;
    if (server.arg("mqttIP")    != config.mqttIP)    rebootRequiredNow = true;

    // 2. Capture values from the web form
    String tTzRegion      = server.arg("tzRegion");
    String tMdns          = server.arg("mdnsName");
    String tStaSSID       = server.arg("staSSID");
    String tStaPass       = server.arg("staPass");
    String tWebUser       = server.arg("webUser");
    String tWebPass       = server.arg("webPass");
    String tMqttTopic     = server.arg("mqttTopic");
    String tMqttUser      = server.arg("mqttUser");
    String tMqttPass      = server.arg("mqttPass");
    String tMqttDNS       = server.arg("mqttDNS");
    String tMqttIP        = server.arg("mqttIP");
    String tRtcTempOffset = server.arg("rtcTempOffset");

    // 3. Validation Logic
    if (tMdns.length() < 3 || tMdns.length() > MAX_WEB_NAME_LEN) {
        server.send(200, "text/html", buildConfigPage("Error: mDNS hostname length invalid", "error"));
        return;
    }
    if (tStaSSID.length() > MAX_SSID_LEN) {
        server.send(200, "text/html", buildConfigPage("Error: SSID length too long", "error"));
        return;
    }
    if (tWebUser.length() == 0 || tWebUser.length() > MAX_WEB_USER_LEN) {
        server.send(200, "text/html", buildConfigPage("Error: WEB User length invalid", "error"));
        return;
    }
    if (tWebPass.length() == 0 || tWebPass.length() > MAX_WEB_PASS_LEN) {
        server.send(200, "text/html", buildConfigPage("Error: WEB Password length invalid", "error"));
        return;
    }

    // 4. Update RAM configuration structure
    config.tzRegion  = tTzRegion;
    config.mdnsName  = tMdns;
    config.webUser   = tWebUser;
    config.webPass   = tWebPass;
    config.mqttTopic = tMqttTopic;
    config.mqttUser  = tMqttUser;
    config.mqttPass  = tMqttPass;
    config.mqttDNS   = tMqttDNS;
    config.mqttIP    = tMqttIP;
    config.rtcTempOffset = tRtcTempOffset.toFloat(); 

    // Handle WiFi Mode Logic
    bool shouldSaveWiFi = false;
    if (tStaSSID.length() > 0 && tStaPass.length() > 0) {
        config.staSSID = tStaSSID;
        config.staPass = tStaPass;
        config.wifiMode = "STA";
        shouldSaveWiFi = true;
    } 
    else if (tStaSSID.length() == 0 && tStaPass.length() == 0) {
        config.staSSID = "";
        config.staPass = "";
        config.wifiMode = "AP";
        shouldSaveWiFi = true; 
    }
    else {
        server.send(200, "text/html", buildConfigPage("Error: Both SSID and Password required for STA mode.", "error"));
        return; 
    }

    // 5. Save System Settings to NVS
    prefs.begin("config", false);
    prefs.putString("tzRegion",  config.tzRegion);
    prefs.putString("mdnsName",  config.mdnsName);
    prefs.putString("webUser",   config.webUser);
    prefs.putString("webPass",   config.webPass);
    prefs.putString("mqttTopic", config.mqttTopic);
    prefs.putString("mqttUser",  config.mqttUser);
    prefs.putString("mqttPass",  config.mqttPass);
    prefs.putString("mqttDNS",   config.mqttDNS);
    prefs.putString("mqttIP",    config.mqttIP);
    prefs.putFloat("rtcTempOffset", config.rtcTempOffset);
    if (shouldSaveWiFi) {
        prefs.putString("staSSID",   config.staSSID);
        prefs.putString("staPass",   config.staPass);
        prefs.putString("wifiMode",  config.wifiMode);
    }
    prefs.end();

    // 6. Save Unit Labels (ID 0 = Group, IDs 1-16 = Units)
    prefs.begin("units", false);
    for (int i = 0; i <maxUnits; i++) { // Loop handles indices 0, 1, ..., 16
        String argName = "uName" + String(i); 
        if (server.hasArg(argName)) {
            String newName = server.arg(argName);
            if (newName.length() > MAX_UNIT_NAME_LEN) {
                newName = newName.substring(0, MAX_UNIT_NAME_LEN);
            }
            units[i].name = newName; 
            prefs.putString(argName.c_str(), units[i].name);
        }
    }
    prefs.end();

    // 7. Send Response to Browser
    if (rebootRequiredNow) {
        server.send(200, "text/html", buildConfigPage("Settings saved. A SYSTEM RESET is required to apply changes.", "warning"));
    } else {
        server.send(200, "text/html", buildConfigPage("Labels updated and saved successfully.", "success"));
    }
}
//---E=================================================================
//+++F=================================================================
// HTML: REGISTRATION PAGE 
//=====================================================================
const char REG_PAGE_TEMPLATE[] PROGMEM = R"=====(
<div class='config-layout'>
  <div class='config-options' style='text-align: center;'>
    %WARNING%
    <h3>Unit Management</h3>
    <form action='/update_reg' method='POST'>
      <label>Select Unit:</label>
      <select name='unit_idx' id='unit_select' class='reg-input' onchange='updateRegUI(true)' %DISABLED%>
        %UNIT_OPTIONS%
      </select>
      <label>SwitchID:</label>
      <input type='text' id='display_mac' class='reg-input reg-readonly' readonly>
      <label>Status:</label>
      <input type='text' id='display_status' class='reg-input reg-readonly' readonly>
      <div class='button-row' style='margin-top:20px;'>
        <button type='submit' name='action' value='Register' id='btn_reg' 
          onclick="document.getElementById('msg_box').innerHTML='<div class=\'warning\'><b>REGISTERING: </b> Wait ~%WAIT%s</div>';" %DISABLED%>
          Register
        </button>
        <button type='submit' name='action' value='Deregister' id='btn_unreg' 
          onclick="if(!confirm('Are you sure you want to deregister this Unit?')) return false; document.getElementById('msg_box').innerHTML='<div class=\'warning\'><b>Deregistering...</b> Wait ~%WAIT%s</div>';" %DISABLED%>
          Deregister
        </button>
        <button type='submit' name='action' value='Delete' id='btn_delete' 
          onclick="if(!confirm('⚠️ DELETE ?\nThis will perform a LOCAL clear WITHOUT Switch confirmation.\nContinue?')) return false;" 
          style='background:#e67e22;'>
          Delete
        </button>
      </div>
    </form>
  </div>
</div>
)=====";
//~~~~~~~~~~buildRegisterPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildRegisterPage(String msg = "", String cssClass = "") {
  String html;
  html.reserve(4000); 
  html = buildHeader(F("Registration"));
  
  html += F("<div id='msg_box' style='min-height: 35px; text-align:center;'>");
  if (msg != "") {
    html += "<div class='" + cssClass + "'><b>" + msg + "</b></div>";
  }
  html += F("</div>");

  String body = String(FPSTR(REG_PAGE_TEMPLATE));
  String options = "";
  
  for (int i = 0; i < maxUnits; i++) {
    options += F("<option value='");
    options += String(i);
    options += F("'>");
    
    if (i == 0) {
        options += F("Group: "); 
    } else {
        options += F("Unit ");
        options += String(i);
        options += F(": ");
    }
    
    options += htmlEscape(units[i].name);
    options += F("</option>");
  }

  String warningBox = "";
  if (!isEspNowActive) {
    warningBox = F("<div style='border: 2px solid #e74c3c; padding: 10px; border-radius: 8px; background: #fdf2f2; margin-bottom: 15px;'>");
    warningBox += F("<strong style='color: #c0392b;'>⚠️ UNABLE TO MANAGE REMOTE UNITS</strong><br>");
    warningBox += F("<span style='font-size: 0.9em;'>ESP-NOW communication disabled. Check WiFi channel configuration.</span>");
    warningBox += F("</div>");
  }

  replacePlaceholder(body, F("%WARNING%"), warningBox);
  replacePlaceholder(body, F("%UNIT_OPTIONS%"), options);
  replacePlaceholder(body, F("%DISABLED%"), !isEspNowActive ? F("disabled") : F(""));
  replacePlaceholder(body, F("%WAIT%"), String(registrationWatchdog/1000));
  
  html += body;
  html += F(R"JS(
  <script>
    let isRegistering = false;

   function setRegistering(state) {
      isRegistering = state;
      const saveBtn = document.getElementById('save-reg-btn');
      if(saveBtn) saveBtn.style.border = state ? '2px solid #e67e22' : ''; 
    }

    document.querySelectorAll('.reg-input').forEach(input => {
      input.addEventListener('input', () => setRegistering(true));
    });

    window.onbeforeunload = function() {
      if (isRegistering) {
        return "Registration is not finished! Are you sure you want to leave?";
      }
    };

    document.querySelector('form').onsubmit = function() {
     isRegistering = false;
    };
    </script>
  )JS");
    html += buildFooter();

  // --- JAVASCRIPT DATA ARRAY GENERATION ---
  html += F("<script>var u=[");
  for (int i = 0; i < maxUnits; i++) {
    String displayMac = units[i].mac;
    String displayStatus = units[i].state;

    if (i == 0) {
        bool groupHasMembers = false;
        for (int g = 0; g < maxGroupMembers; g++) {
            if (groupMembers[g].mac != "Unknown" && groupMembers[g].mac != "") {
                groupHasMembers = true;
                break;
            }
        }
        
        if (groupHasMembers) {
            displayMac = "Group Active"; 
            displayStatus = "REGISTERED";
        } else {
            displayMac = "Unknown";
            displayStatus = "?";
        }
    }

    html += F("{m:'"); 
    html += displayMac; 
    html += F("',s:'");
    html += displayStatus;
    html += F("'}");
    if (i < maxUnits - 1) html += F(",");
  }

  // --- UI UPDATE LOGIC ---
  html += F("]; function updateRegUI(isUserChange){");
  html += F("  var i=document.getElementById('unit_select').value;");
  html += F("  localStorage.setItem('reg_sel', i);");
  html += F("  var d=u[i];");
  html += F("  document.getElementById('display_mac').value=d.m;");
  html += F("  document.getElementById('display_status').value=d.s;");
  
  // Logic Fix: Check if it's Group (index 0)
  html += F("  var isU=(d.m==='Unknown'||d.m==='00:00:00:00:00:00'||d.m==='');");
  html += F("  var isGrp=(i == 0);"); 
  
  html += F("  var isRadioOK = "); html += (isEspNowActive ? F("true;") : F("false;"));
  
  // REGISTER Button: Enable if Radio is OK AND (Unit is unassigned OR it's a Group)
  html += F("  document.getElementById('btn_reg').disabled = !isRadioOK || (!isU && !isGrp);");
  
  html += F("  document.getElementById('btn_unreg').disabled = (!isRadioOK || isU);");
  html += F("  document.getElementById('btn_delete').disabled = isU;");
  html += F("  if(isUserChange === true) { document.getElementById('msg_box').innerHTML=''; }");
  html += F("} window.onload=function(){");
  html += F("  var s=localStorage.getItem('reg_sel'); if(s!==null){document.getElementById('unit_select').value=s;}");
  html += F("  updateRegUI(false); };</script>");

  return html;
}
//~~~~~~~~~~handleRegisterPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleRegisterPage() {
  if (!isAuthenticated()) return;
  server.send(200, "text/html", buildRegisterPage());
}
//~~~~~~~~~~handleUpdateReg~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
/*void handleUpdateReg() {
    if (!isAuthenticated()) return;
    if (server.hasArg("unit_idx") && server.hasArg("action")) {
        int idx = server.arg("unit_idx").toInt(); // 0 is Group, 1-16 are Units
        String action = server.arg("action");
        String msg = "";
        String cssClass = "";
        // Determine if this is a Group action (Targeting Index 0)
        bool isGrp = (idx == 0);

        // Handle DELETE action (Local only)
        if (action == "Delete") {
            setUnitMac(idx, "Unknown"); // Removed +1
            units[idx].state = "?";
            units[idx].ack = 0;
            msg = isGrp ? "DELETE: Group locally." : "DELETE: Unit locally.";
            cssClass = "success";
            server.send(200, "text/html", buildRegisterPage(msg, cssClass));
            return;
        }       
        currentRegResult = REG_WAITING;
        capturedSlaveMac = "";
        bool isRegAction = (action == "Register");
        pendingUnitIdx = idx;
        // CALL BROADCAST: Pass 'idx' directly and the 'isGrp' flag
        DEBUG_PRINTLN ("[HANDEL UPDATE REG] Resitering");
        sendBroadCntr = sendBroadRegCntr; // Reduce Broadcast counter during REG/UNREG process
        broadcastSlave((byte)idx, isRegAction, isGrp); 
        sendBroadCntr = sendBroadOperCntr; // Restore Broadcast counter for normal operation

        unsigned long startWin = millis();
        
        while (currentRegResult == REG_WAITING && (millis() - startWin < registrationWatchdog)) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }

        if (action == "Register") {
            if (currentRegResult == REG_SUCCESS_FB || currentRegResult == REG_SUCCESS_FA) {
                setUnitMac(idx, capturedSlaveMac);
                units[idx].state = "OFF";
                units[idx].ack = 0;
                vTaskDelay(pdMS_TO_TICKS(250)); 
                
                msg = (currentRegResult == REG_SUCCESS_FB) ? "REGISTRATION: Success." : "REGISTRATION: Update. <br> Switch is in Operation Mode.<br>Registration Confirmed";
                cssClass = "success";
            } 
            else if (currentRegResult == REG_FAILURE_FD) {
                msg = "REGISTRATION: Error.<br>"
                "Switch Memory Full.<br>"
                "This Switch cannot accept more Controllers or Units.<br>";
                cssClass = "error";
            } 
            else {
                msg = "REGISTRATION: Timeout.<br>"
                "No response from Switch. <br>"
                "Retry registration when Switch comes back online.";
                cssClass = "error";
            }
        }
        else if (action == "Deregister") {
            if (currentRegResult == REG_SUCCESS_FC) {
                setUnitMac(idx, "Unknown"); // Removed +1
                units[idx].state = "?";
                units[idx].ack = 0;
                msg = "DEREGISTRATION: Success.<br>"
                "Removal Confirmed.";
                cssClass = "success";
            }
            else if (currentRegResult == REG_SUCCESS_FA) {
                msg = "DEREGISTRATION: Refused. <br>"
                "Switch is in Operation Mode.<br>";
                cssClass = "warning";
            }             
            else {
                units[idx].state = "DEAD";
                units[idx].ack = 0;
                msg = "DEREGISTRATION: Timeout. <br>"
                "No response from Switch. <br>"
                "Retry deregistration when Switch comes back online.";
                cssClass = "error";
            }
        }
        currentRegResult = REG_IDLE;
        server.send(200, "text/html", buildRegisterPage(msg, cssClass));
        return;
    }
    server.sendHeader("Location", "/register");
    server.send(303);
}*/
void handleUpdateReg() {
    if (!isAuthenticated()) return;
    if (server.hasArg("unit_idx") && server.hasArg("action")) {
        int idx = server.arg("unit_idx").toInt(); // 0 is Group, 1-16 are Units
        String action = server.arg("action");
        String msg = "";
        String cssClass = "";
        // Determine if this is a Group action (Targeting Index 0)
        bool isGrp = (idx == 0);

        // Handle DELETE action (Local only)
        if (action == "Delete") {
            // --- START NECESSARY CHANGE ---
            if (isGrp) {
                prefs.begin("group_reg", false);
                for (int i = 0; i < maxGroupMembers; i++) {
                    groupMembers[i].mac = "";
                    groupMembers[i].name = "N.A.";
                    prefs.putString(("gMac" + String(i)).c_str(), "");
                    prefs.putString(("gName" + String(i)).c_str(), "N.A.");
                }
                prefs.end();
            }
            // --- END NECESSARY CHANGE ---

            setUnitMac(idx, "Unknown"); // Removed +1
            units[idx].state = "?";
            units[idx].ack = 0;
            msg = isGrp ? "DELETE: Group locally." : "DELETE: Unit locally.";
            cssClass = "success";
            server.send(200, "text/html", buildRegisterPage(msg, cssClass));
            return;
        }        
        currentRegResult = REG_WAITING;
        capturedSlaveMac = "";
        bool isRegAction = (action == "Register");
        pendingUnitIdx = idx;
        // CALL BROADCAST: Pass 'idx' directly and the 'isGrp' flag
        DEBUG_PRINTLN ("[HANDEL UPDATE REG] Resitering");
        sendBroadCntr = sendBroadRegCntr; // Reduce Broadcast counter during REG/UNREG process
        broadcastSlave((byte)idx, isRegAction, isGrp); 
        sendBroadCntr = sendBroadOperCntr; // Restore Broadcast counter for normal operation

        unsigned long startWin = millis();
        
        while (currentRegResult == REG_WAITING && (millis() - startWin < registrationWatchdog)) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }

        if (action == "Register") {
            if (currentRegResult == REG_SUCCESS_FB || currentRegResult == REG_SUCCESS_FA) {
                setUnitMac(idx, capturedSlaveMac);
                units[idx].state = "OFF";
                units[idx].ack = 0;
                vTaskDelay(pdMS_TO_TICKS(250)); 
                
                msg = (currentRegResult == REG_SUCCESS_FB) ? "REGISTRATION: Success." : "REGISTRATION: Update. <br> Switch is in Operation Mode.<br>Registration Confirmed";
                cssClass = "success";
            }  
            else if (currentRegResult == REG_FAILURE_FD) {
                msg = "REGISTRATION: Error.<br>"
                "Switch Memory Full.<br>"
                "This Switch cannot accept more Controllers or Units.<br>";
                cssClass = "error";
            }  
            else {
                msg = "REGISTRATION: Timeout.<br>"
                "No response from Switch. <br>"
                "Retry registration when Switch comes back online.";
                cssClass = "error";
            }
        }
        else if (action == "Deregister") {
            if (currentRegResult == REG_SUCCESS_FC) {
                setUnitMac(idx, "Unknown"); // Removed +1
                units[idx].state = "?";
                units[idx].ack = 0;
                msg = "DEREGISTRATION: Success.<br>"
                "Removal Confirmed.";
                cssClass = "success";
            }
            else if (currentRegResult == REG_SUCCESS_FA) {
                msg = "DEREGISTRATION: Refused. <br>"
                "Switch is in Operation Mode.<br>";
                cssClass = "warning";
            }              
            else {
                units[idx].state = "DEAD";
                units[idx].ack = 0;
                msg = "DEREGISTRATION: Timeout. <br>"
                "No response from Switch. <br>"
                "Retry deregistration when Switch comes back online.";
                cssClass = "error";
            }
        }
        currentRegResult = REG_IDLE;
        server.send(200, "text/html", buildRegisterPage(msg, cssClass));
        return;
    }
    server.sendHeader("Location", "/register");
    server.send(303);
}
//---F=================================================================
//+++G=================================================================
// HTML: SCHEDULE 
//=====================================================================
//~~~~~~~~~ SCHEDULER_TEMPLATE ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
const char SCHEDULER_TEMPLATE[] PROGMEM = R"=====(
<!DOCTYPE html>
<html>
<head>
    <meta charset='UTF-8'>
    <meta name='viewport' content='width=device-width, initial-scale=1'>
    <title>Weekly Scheduler</title>
    <link rel='stylesheet' href='/styles.css'>
</head>
</html>
)=====";
//~~~~~~~~~~buildSchedulerPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildSchedulerPage(int unit, const String& statusMessage) {
    String html = buildHeader(F("Weekly Scheduler"));
    html.reserve(4000); 
    
    if (statusMessage.length() > 0) html += statusMessage; 

    // --- 1. Find the first valid PHYSICAL unit (1-16) ---
    int firstValidUnit = 0;
    int registeredCount = 0;
    
    // Start at 1 to skip the Group Unit (0)
    for (int i = 1; i < maxUnits; i++) {
        if (units[i].mac != "Unknown") {
            if (firstValidUnit == 0) firstValidUnit = i; // Store the actual index
            registeredCount++;
        }
    }

    // If requested unit is invalid or unknown, pivot to first valid physical unit
    // Note: 'unit' from UI is 1-based, matching our array index 1-16
    if (unit < 1 || unit >= maxUnits || units[unit].mac == "Unknown") {
        unit = (firstValidUnit == 0) ? 1 : firstValidUnit;
    }

    html += F("<div class='centered'>");
    
    if (registeredCount == 0) {
        html += F("<form><select disabled><option>No units registered</option></select></form></div>");
        html += F("<p class='centered'>Please register units in the System page first.</p>");
    } else {
        html += F("<form id='unitForm' action='/schedule' method='GET'>");
        html += F("<b>Select Unit:</b> <select name='unit' onchange='this.form.submit()'>");
        
        // Loop from 1 to 16 to skip Unit 0
        for (int u = 1; u < maxUnits; u++) {
            if (units[u].mac != "Unknown") {
                html += "<option value='" + String(u) + "'" + (u == unit ? " selected" : "") + ">";
                html += "Unit " + String(u) + " - " + htmlEscape(units[u].name);
                html += "</option>";
            }
        }
        html += F("</select></form></div>");
        
        html += buildWeeklyForm(unit);
    }

    html += buildFooter();
    return html;
}
//~~~~~~~~~~buildWeeklyForm~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildWeeklyForm(int unit) {
    const char* dayNames[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    // Fixed: Using 1:1 mapping for physical units 1-16
    int uIdx = unit; 
    String html;
    html.reserve(8500);

    html += F("<form action='/saveSchedule' method='POST'>");
    html += "<input type='hidden' name='unit' value='" + String(unit) + "'>";
    html += F("<div class='table-responsive'><table>");
    
    html += F("<tr><th>Event</th>");
    for (int d = 0; d < 7; d++) {
        html += "<th>" + String(dayNames[d]) + "</th>";
    }
    html += F("</tr>");

    html += F("<tr><td><b>Copy Monday</b></td><td>-</td>");
    for (int col = 1; col < 7; col++) {
        int dIdx = UI_TO_WDAY[col];
        html += "<td><input type='checkbox' name='recur_" + String(dIdx) + "'></td>";
    }
    html += F("</tr>");

    for (int e = 0; e < eventsPerDay; e++) {
        html += "<tr><td>Event " + String(e + 1) + "</td>";
        for (int col = 0; col < 7; col++) {
            int dIdx = UI_TO_WDAY[col];
            // Fixed Indexing
            int totalMins = scheduleRAM[uIdx][dIdx][e].minutes;
            bool isOn = scheduleRAM[uIdx][dIdx][e].turnOn;
            bool isEn = scheduleRAM[uIdx][dIdx][e].enabled;
            
            String timeStr = "";
            if (totalMins >= 0 && totalMins < 1440) {
                char buf[6];
                sprintf(buf, "%02d:%02d", totalMins / 60, totalMins % 60);
                timeStr = String(buf);
            }

            html += F("<td>");
            html += "<input type='time' name='t" + String(dIdx) + "_e" + String(e) + "' value='" + timeStr + "'>";
            html += "<br><select name='s" + String(dIdx) + "_e" + String(e) + "'>";
            html += "<option value='1'" + String(isOn ? " selected" : "") + ">ON</option>";
            html += "<option value='0'" + String(!isOn ? " selected" : "") + ">OFF</option></select>";
            html += "<br><label style='font-size:0.8em;'><input type='checkbox' name='en" + String(dIdx) + "_e" + String(e) + "'" + (isEn ? " checked" : "") + "> Active</label>";
            html += F("</td>");
        }
        html += F("</tr>");
    }
    html += F("</table></div>");

    html += F("<div class='save-button' style='margin-top:20px; text-align:center;'>"); 
    if (!isSystemHealthy()) {
        html += F("<button type='button' class='disable-button' disabled>Scheduler Offline</button>");
    } else {
        html += F("<button type='submit' class='btn-save'>Save Weekly Schedule</button>");
    }
    html += F("</div></form>");

    return html;
}
//~~~~~~~~~~handleScheduler~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleScheduler() {
    if (!isAuthenticated()) return;
    int unit = server.hasArg("unit") ? server.arg("unit").toInt() : 1;
    String msg = "";
    if (server.hasArg("save")) {
        msg = F("<div class='success'>Settings Saved Successfully</div>");
    } 
    else if (server.hasArg("unit")) {
        msg = "<div class='success' style='background-color: #d1ecf1; color: #0c5460; border: 1px solid #bee5eb;'>";
        msg += "Data Loaded for Unit " + String(unit);
        msg += "</div>";
    }
    else if (!isSystemHealthy())
    {
        msg = "<div class='error'>";
        // \xE2\x9A\xA0\xEF\xB8\x8F is the C++ byte sequence for the Yellow Emoji Triangle
        msg += "\xE2\x9A\xA0\xEF\xB8\x8F Scheduler Stopped see System page";
        msg += "</div>";
    }
    server.send(200, "text/html", buildSchedulerPage(unit, msg));
}
//~~~~~~~~~~handleSaveSchedule~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleSaveSchedule() {
    if (!isAuthenticated()) return;

    int unit = server.arg("unit").toInt();   
    int uIdx = unit; 

    prefs.begin("schedule", false);

    for (int d = 0; d < 7; d++) {
        bool copyMonday = (d != 1 && server.hasArg("recur_" + String(d)));
        int sourceDay = copyMonday ? 1 : d;
        
        String dataToSave = "";
        for (int e = 0; e < eventsPerDay; e++) {
            String t = server.arg("t" + String(sourceDay) + "_e" + String(e));
            String s = server.arg("s" + String(sourceDay) + "_e" + String(e));
            bool en = server.hasArg("en" + String(sourceDay) + "_e" + String(e));

            if (t.length() == 5) { 
                int h = t.substring(0, 2).toInt();
                int m = t.substring(3, 5).toInt();
                int mins = h * 60 + m;

                if (dataToSave.length() > 0) dataToSave += ",";
                dataToSave += String(mins) + "," + (s == "1" ? "1" : "0") + "," + (en ? "1" : "0");
            }
        }
        
        char key[16];
        sprintf(key, "u%d_d%d", uIdx, d);
        prefs.putString(key, dataToSave);
        
        parseStringToRAM(uIdx, d, dataToSave); 
    }
    
    prefs.end();

    server.sendHeader("Location", "/schedule?unit=" + String(unit) + "&save=ok");
    server.send(303);
}
//---G=================================================================
//+++H=================================================================
// HTML: UNITS 
//=====================================================================
//~~~~~~~~~~buildUnitsPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildUnitsPage(const String& statusMessage) {
  String html = buildHeader(F("Units Status"));
  
  if (statusMessage.length() > 0) {
    html += F("<div class='status-msg' style='text-align:center; padding:10px;'><b>");
    html += htmlEscape(statusMessage);
    html += F("</b></div>");
  }
  
  // Insert the grid for Units 1-16
  html += buildUnitsForm();

  // Optimized JavaScript with ID-based mapping
  html += F(R"JS(
    <script>
    function updateUnits() {
      fetch('/unitsJSON')
        .then(response => response.json())
        .then(data => {
          // data.units contains objects like { "id": 0, "s": "OFF" }
          data.units.forEach((unit) => {
            const label = document.getElementById('state_' + unit.id);
            const card = document.getElementById('card_' + unit.id);
            
            // Safety: Unit 0 doesn't exist in buildUnitsForm, so we skip if not found
            if (!label) return;

            label.innerText = unit.s;
            label.className = 'state-label'; 
            
            if (card) card.classList.remove('unit-card-dead');

            if (unit.s === 'ON') {
                label.classList.add('state-on');
            } else if (unit.s === 'OFF') {
                label.classList.add('state-off');
            } else if (unit.s === 'DEAD') {
                label.classList.add('state-dead');
                if (card) card.classList.add('unit-card-dead');
            } else {
                label.classList.add('state-unknown');
            }
          });
        })
        .catch(err => console.log("Update failed - user likely navigating..."));
    }
    
    // Auto-refresh every 3 seconds
    setInterval(updateUnits, 3000);
    </script>
  )JS");

  html += buildFooter();
  return html;
}
//~~~~~~~~~~buildUnitsForm~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildUnitsForm() {
    String html;
    html.reserve(4000); 
    html += F("<div class='status-grid'>");
    
    for (int i = 1; i < maxUnits; i++) {
        const char* stateClass = "state-unknown";
        const char* cardClass  = "";
        
        if (units[i].state == "DEAD") {
            stateClass = "state-dead";
            cardClass  = "unit-card-dead";
        } else if (units[i].state == "ON") {
            stateClass = "state-on";
        } else if (units[i].state == "OFF") {
            stateClass = "state-off";
        }

        bool isRegistered = (units[i].mac != "Unknown" && units[i].mac != "");
        const char* nameStyle = isRegistered ? " style='color:#0000cc;'" : "";

        html += F("<div id='card_");
        html += String(i);
        html += F("' class='unit-card ");
        html += cardClass;
        html += F("'>");

        // Header
        html += F("<h4 class='unit-header'");
        html += nameStyle;
        html += F(">");
        html += htmlEscape(units[i].name);
        html += F("</h4>");

        // MAC Row - Removed 5px margin
        html += F("<div class='mac-row' style='margin:0;'><b>SwitchID:</b> ");
        html += F("<span class='unit-mac' style='margin:0;'>");
        html += units[i].mac;
        html += F("</span></div>");

        // State Row - Overriding the 8px margin-top to 2px
        html += F("<div class='state-row' style='margin-top:2px;'>Status: <span id='state_");
        html += String(i);
        html += F("' class='state-label ");
        html += stateClass;
        html += F("'>");
        html += units[i].state;
        html += F("</span></div></div>");
    }
    
    html += F("</div>");
    return html;
}
//~~~~~~~~~~handleUnits~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleUnits() {
  if (!isAuthenticated()) return;
  server.send(200, "text/html", buildUnitsPage());
}
//~~~~~~~~~~handleUnitsJSON~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleUnitsJSON() {
    if (!isAuthenticated()) return;
    
    String json = F("{\"units\":[");
    for (int i = 0; i < maxUnits; i++) {
        json += F("{\"id\":");
        json += String(i);
        json += F(",\"s\":\"");
        
        if (i == 0) {
            // Send Member Count for the Group
            int count = 0;
            for (int g = 0; g < maxGroupMembers; g++) {
                if (groupMembers[g].mac != "Unknown" && groupMembers[g].mac != "") {
                    count++;
                }
            }
            json += String(count);
            json += F(" Members");
        } else {
            // Send standard status (ON/OFF/DEAD)
            json += units[i].state;
        }
        
        json += F("\"}");
        if (i < maxUnits - 1) json += F(",");
    }
    json += F("]}");
    server.send(200, "application/json", json);
}
//---H=================================================================
//+++I=================================================================
// HTML: MASTERS 
//=====================================================================
//~~~~~~~~~~buildMastersPage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
String buildMastersPage(const String& statusMessage) {
    String html = buildHeader(F("Controller Status"));
    int discovered = 0;
    for(int i = 0; i < maxMasters; i++) {
        if(masters[i].mac != "Unknown") discovered++;
    }
    html += F("<div class='centered'>");
    html += "<h3>Controller Dashboard: " + String(discovered) + " / " + String(maxMasters) + "</h3>";
    if (masterRegistryFull) {
            html += F("<div class='error'>&#9888; Controller Registry Full: No more slots available!</div>");
    }
    if (statusMessage.length() > 0) {
        html += statusMessage; 
    }
    html += F("<button type='button' onclick='clearAll()' style='background:#dc3545; color:white; border:none; padding:8px 15px; border-radius:4px; cursor:pointer; margin: 10px 0;'>🗑️ Clear All Controllers</button>");
    html += F("</div>");
    html += F("<form action='/saveMasters' method='POST'>");
    html += F("<div style='display: flex; justify-content: center;'>");
    html += F("<div class='status-grid' style='width: 100%; max-width: 1200px;'>");
    for (int i = 0; i < maxMasters; i++) {
        bool isKnown = (masters[i].mac != "Unknown");
        String cardID = "card_" + String(i);
        html += "<div id='" + cardID + "' class='unit-card' style='transition: 0.3s; ";
        html += isKnown ? "border:1px solid #ddd; opacity:1;" : "border:2px dashed #ccc; opacity:0.6;";
        html += "'>";
        html += "<input type='text' id='name_" + String(i) + "' name='mName" + String(masters[i].number) + 
                "' value='" + htmlEscape(masters[i].name) + 
                "' style='width:90%; text-align:center; font-weight:bold; margin:10px 0;' " +
                (isKnown ? "" : "readonly placeholder='Empty Slot'") + ">";
        html += "<div class='mac-row'>ControllerID: <span id='mac_" + String(i) + "'>" + (isKnown ? masters[i].mac : "---") + "</span></div>";
        html += "<div class='state-row'>Status:<br><span id='state_" + String(i) + "' class='state-label ";
        html += (masters[i].state == "Alive" ? "state-on" : "state-unknown");
        html += "'>" + (isKnown ? masters[i].state : "?") + "</span></div>";
        html += "</div>"; 
    }
    html += F("</div></div>");
    html += F("<div style='text-align:center; margin-top:30px;'><input type='submit' value='Save Controller Names'></div></form>");
    html += F(R"JS(
    <script>
    function clearAll() {
        if(confirm("Delete all Controllers and reset names?")) {
            fetch('/clearAllMasters', { method: 'POST' }).then(() => location.href='/masters');
        }
    }
    function updateMasters() {
        fetch('/mastersJSON')
            .then(response => response.json())
            .then(data => {
                data.masters.forEach((m, i) => {
                    const macSpan = document.getElementById('mac_' + i);
                    const stateSpan = document.getElementById('state_' + i);
                    const nameInput = document.getElementById('name_' + i);
                    const card = document.getElementById('card_' + i);
                    if (!macSpan || !stateSpan || !nameInput || !card) return;
                    if (m.mac !== "Unknown") {
                        macSpan.innerText = m.mac;
                        stateSpan.innerText = m.state;
                        if(nameInput.hasAttribute('readonly')) {
                            nameInput.removeAttribute('readonly');
                            nameInput.placeholder = '';
                            card.style.border = "1px solid #ddd";
                            card.style.opacity = "1";
                        }
                        stateSpan.classList.remove('state-on', 'state-dead', 'state-unknown');
                        if (m.state === "Alive") stateSpan.classList.add('state-on');
                        else if (m.state === "Battery Low") stateSpan.classList.add('state-dead');
                        else stateSpan.classList.add('state-unknown');
                    }
                });
            });
    }
    setInterval(updateMasters, 3000);
    </script>
    )JS");
    html += buildFooter();
    return html;
}
//~~~~~~~~~~handleMastersManager~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleMastersManager() {
    if (!isAuthenticated()) return;
    String msg = "";
    if (server.hasArg("save")) {
      msg = F("<div class='success'>Settings Saved Successfully</div>");    
    }
    server.send(200, "text/html", buildMastersPage(msg));
}

//~~~~~~~~~~handleSaveMasters~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleSaveMasters() {
    if (!isAuthenticated()) return;
    for (int i = 0; i < maxMasters; i++) {
        String formKey = "mName" + String(masters[i].number);
        if (server.hasArg(formKey)) {
            String newName = server.arg(formKey);
            newName.trim();
            if (newName.length() > 0 && newName != masters[i].name) {
                setMasterName(masters[i].number, newName);
            }
        }
    }
    server.sendHeader("Location", "/masters?save=1");
    server.send(303);
}
//~~~~~~~~~~handleMastersJSON~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleMastersJSON() {
    String json = F("{\"masters\":[");
    for (int i = 0; i < maxMasters; i++) {
        json += F("{");
        json += F("\"mac\":\"");
        json += masters[i].mac;
        json += F("\",");
        json += F("\"state\":\"");
        json += masters[i].state;
        json += F("\"");
        json += F("}");
        if (i < maxMasters - 1) json += F(",");
    }
    json += F("]}");
    server.send(200, "application/json", json);
}
//---I=================================================================
//+++J=================================================================
// HTML: MANAGE 
//=====================================================================
//~~~~~~~~~ MANAGE_PAGE_TEMPLATE ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
const char MANAGE_PAGE_TEMPLATE[] PROGMEM = R"=====(
<div class='centered'>
  <div class='wifi-form' style='max-width: 320px; margin: 10px auto; padding: 15px;'>
    %WA%
    <h3 style='margin-top:0;'>Unit Control</h3>
    <form action='/control' method='GET'>
      <label style='font-size: 0.9em;'>Select Unit:</label>
      <select name='idx' id='unitSelect' style='width:100%; margin:10px 0; padding: 5px;' %DI%>
        %UN%
      </select>
      <div style='display: flex; gap: 10px; margin-top: 10px;'>
        <button type='submit' name='state' value='1' style='background:#2ecc71; flex:1; padding: 10px;' %DI%>ON</button>
        <button type='submit' name='state' value='0' style='background:#e74c3c; flex:1; padding: 10px;' %DI%>OFF</button>
      </div>
    </form>
  </div>
</div>
<script>
function updateUnits() {
  fetch('/unitsJSON')
    .then(response => response.json())
    .then(data => {
      const select = document.getElementById('unitSelect');
      if (!select) return;
      
      // Update each option label with latest state
      const options = select.options;
      for (let i = 0; i < options.length; i++) {
        const val = parseInt(options[i].value);
        if (val < 0 || val >= data.units.length) continue;
        
        const state = data.units[val].s;
        
        // Rebuild option text with updated state
        const text = options[i].text.replace(/\[.*\]/, 
          '[' + (state === 'DEAD' ? '!!! DEAD !!!' : state) + ']');
        options[i].text = text;
        
        // Highlight selected option based on state
        if (state === 'ON')        options[i].style.color = '#2ecc71';
        else if (state === 'OFF')  options[i].style.color = '#e74c3c';
        else if (state === 'DEAD') options[i].style.color = '#e74c3c';
        else                       options[i].style.color = '';
      }
    })
    .catch(err => console.log("Update failed - user likely navigating..."));
}

setInterval(updateUnits, 3000);
</script>
)=====";

//~~~~~~~~~~handleManage~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
/*void handleManage() {
  if (!isAuthenticated()) return;
  String html;
  html.reserve(4000); 
  html = buildHeader(F("Manage Units"));

  String warningBox = "";
  String disabledAttr = "";
  if (!isEspNowActive) {
    disabledAttr = F("disabled");
    warningBox = F("<div style='border: 2px solid #e74c3c; padding: 10px; border-radius: 8px; background: #fdf2f2; margin-bottom: 15px;'>");
    warningBox += F("<strong style='color: #c0392b;'>⚠️ UNABLE TO MANAGE REMOTE UNITS</strong><br>");
    warningBox += F("<span style='font-size: 0.9em;'>ESP-NOW communication disabled. Check WiFi channel configuration.</span>");
    warningBox += F("</div>");
  }

  String options = "";
  for (int i = 0; i < maxUnits; i++) {
    // Show Group 0 always, and Units 1-16 only if they have a MAC registered
    if (i == 0 || (units[i].mac != "" && units[i].mac != "Unknown")) {
      options += F("<option value='");
      options += String(i);
      
      int currentIdx = server.hasArg("idx") ? server.arg("idx").toInt() : -1;
      if (i == currentIdx) options += F("' selected");
      options += F("'>");

      if (i == 0) {
        // --- UNIT 0: GROUP LOGIC ---
        options += F("Group: ");
        options += htmlEscape(units[i].name);
        
        // Calculate current member count
        int memberCount = 0;
        for (int g = 0; g < maxGroupMembers; g++) {
          if (groupMembers[g].mac != "Unknown" && groupMembers[g].mac != "") {
            memberCount++;
          }
        }
        options += F(" [");
        options += String(memberCount);
        options += F(" Members]");
      } else {
        // --- UNITS 1-16: INDIVIDUAL LOGIC ---
        options += F("Unit ");
        options += String(i);
        options += F(": ");
        options += htmlEscape(units[i].name);
        options += F(" [");
        if (units[i].state == "DEAD") {
          options += F("!!! DEAD !!!");
        } else {
          options += units[i].state;
        }
        options += F("]");
      }
      options += F("</option>");
    }
  }

  if (options == "") options = F("<option value='-1'>No units registered</option>");

  String body = FPSTR(MANAGE_PAGE_TEMPLATE);
  body.replace(F("%WA%"), warningBox);
  body.replace(F("%UN%"), options);
  body.replace(F("%DI%"), disabledAttr);
  
  html += body;
  html += buildFooter();
  server.send(200, "text/html", html);
}*/
void handleManage() {
  if (!isAuthenticated()) return;
  String html;
  html.reserve(4000); 
  html = buildHeader(F("Manage Units"));

  String warningBox = "";
  String disabledAttr = "";
  if (!isEspNowActive) {
    disabledAttr = F("disabled");
    warningBox = F("<div style='border: 2px solid #e74c3c; padding: 10px; border-radius: 8px; background: #fdf2f2; margin-bottom: 15px;'>");
    warningBox += F("<strong style='color: #c0392b;'>⚠️ UNABLE TO MANAGE REMOTE UNITS</strong><br>");
    warningBox += F("<span style='font-size: 0.9em;'>ESP-NOW communication disabled. Check WiFi channel configuration.</span>");
    warningBox += F("</div>");
  }

  // --- Step 1: Pre-calculate member count for the Group ---
  int memberCount = 0;
  for (int g = 0; g < maxGroupMembers; g++) {
    if (groupMembers[g].mac != "Unknown" && groupMembers[g].mac != "") {
      memberCount++;
    }
  }

  String options = "";
  int currentIdx = server.hasArg("idx") ? server.arg("idx").toInt() : -1;

  for (int i = 0; i < maxUnits; i++) {
    bool shouldShow = false;
    
    // Logic: Show Group 0 ONLY if it has members.
    // Show Units 1-16 if they have a registered MAC.
    if (i == 0) {
      if (memberCount > 0) shouldShow = true;
    } else {
      if (units[i].mac != "" && units[i].mac != "Unknown") shouldShow = true;
    }

    if (shouldShow) {
      options += F("<option value='");
      options += String(i);
      if (i == currentIdx) options += F("' selected");
      options += F("'>");

      if (i == 0) {
        options += F("Group: ");
        options += htmlEscape(units[i].name);
        options += F(" [");
        options += String(memberCount);
        options += F(" Members]");
      } else {
        options += F("Unit ");
        options += String(i);
        options += F(": ");
        options += htmlEscape(units[i].name);
        options += F(" [");
        if (units[i].state == "DEAD") {
          options += F("!!! DEAD !!!");
        } else {
          options += units[i].state;
        }
        options += F("]");
      }
      options += F("</option>");
    }
  }

  if (options == "") {
    options = F("<option value='-1'>No units registered</option>");
  }

  String body = FPSTR(MANAGE_PAGE_TEMPLATE);
  body.replace(F("%WA%"), warningBox);
  body.replace(F("%UN%"), options);
  body.replace(F("%DI%"), disabledAttr);
  
  html += body;
  html += buildFooter();
  server.send(200, "text/html", html);
}
//~~~~~~~~~~handleControl~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleControl() {
  if (!isAuthenticated()) return;
  
  if (server.hasArg("idx") && server.hasArg("state")) {
    int idx = server.arg("idx").toInt();
    bool requestedState = (server.arg("state") == "1"); 

    if (idx >= 0 && idx < maxUnits) {
      bool isGrp = (idx == 0);

      // --- Group Safety Check ---
      if (isGrp) {
        int memberCount = 0;
        for (int g = 0; g < maxGroupMembers; g++) {
          if (groupMembers[g].mac != "" && groupMembers[g].mac != "Unknown") {
            memberCount++;
          }
        }
        if (memberCount == 0) {
          server.sendHeader("Location", "/manage?error=empty");
          server.send(303);
          return;
        }

        // Set ALL units in the group to '?' in RAM
        for (int i = 1; i < maxUnits; i++) {
          for (int g = 0; g < maxGroupMembers; g++) {
            if (units[i].mac != "" && units[i].mac == groupMembers[g].mac) {
              units[i].state = "?"; 
            }
          }
        }
        units[0].state = "?"; // Set Group UI itself to pending
      } else {
        // Individual Unit: Set to '?'
        units[idx].state = "?";
      }

      // Prepare redirect
      String redirectUrl = "/manage?idx=" + String(idx);
      server.sendHeader("Location", redirectUrl);
      server.send(303); 

      // Execute the actual ESP-NOW broadcast
      broadcastSlave((byte)idx, requestedState, isGrp);
      return; 
    }
  }
  server.sendHeader("Location", "/manage");
  server.send(303); 
}
//---J=================================================================
//+++K=================================================================
// HTML: RESTART 
//=====================================================================
//~~~~~~~~~~handleRestart~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleRestart() {
    if (!isAuthenticated()) return;
    String html;
    html.reserve(1500); 
    html =  F("<!DOCTYPE html><html><head><meta charset='UTF-8'><title>Restarting</title>");
    html += F("<style>body{background-color:#e6f2ff;color:#0000cc;font-family:Arial,sans-serif;text-align:center;padding-top:100px;margin:0;}");
    html += F(".card{background:white;display:inline-block;padding:40px;border-radius:10px;border:2px solid #0000cc;box-shadow:0 4px 10px rgba(0,0,0,0.1);max-width:400px;}");
    html += F("h2{color:#e74c3c;} p{margin:15px 0; font-weight:bold;}</style></head><body>");
    html += F("<div class='card'><h2>! System Restarting !</h2>");
    html += F("<p>The server is performing a warm reset.</p>");
    html += F("<p>Please wait ~10 seconds while the system reboots.</p>");
    html += F("<div style='font-size:0.9em;color:#666;'>Redirecting you back home...</div></div>");
    html += F("<script>setTimeout(function(){window.location.href='/';},10000);</script>");
    html += F("</body></html>");
    server.send(200, "text/html", html);
    vTaskDelay(pdMS_TO_TICKS(500)); 
    DEBUG_PRINTLN(F("[SYSTEM] Web-triggered Warm Reset...")); 
    ESP.restart();
}
//---K=================================================================
//+++L=================================================================
// HTML: LOGOUT
//=====================================================================
//~~~~~~~~~~handleLogout~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleLogout() {
    DEBUG_PRINTF("[WEB] Manager from %s logged out.\n", currentManagerIP.toString().c_str());
    currentManagerIP = IPAddress(0,0,0,0); 
    lastActivityTime = 0;
    String html;
    html.reserve(2000); 
    html =  F("<!DOCTYPE html><html><head><meta charset='UTF-8'><title>Logged Out</title>");
    html += F("<style>body{background-color:#e6f2ff;color:#0000cc;font-family:Arial,sans-serif;text-align:center;padding-top:100px;margin:0;}");
    html += F(".card{background:white;display:inline-block;padding:40px;border-radius:10px;border:2px solid #0000cc;box-shadow:0 4px 10px rgba(0,0,0,0.1);max-width:400px;}");
    html += F("h2{color:#8e44ad;} p{margin:15px 0; font-weight:bold;}");
    html += F(".btn{display:inline-block;margin-top:20px;padding:10px 20px;background-color:#0000cc;color:white;text-decoration:none;border-radius:4px;font-weight:bold;}");
    html += F(".btn:hover{background-color:#3333ff;}</style></head><body>");
    html += F("<div class='card'><h2>🔒 Logged Out</h2>");
    html += F("<p>Your session has ended and the lock is released.</p>");
    html += F("<p>Other managers can now access the system.</p>");
    html += F("<a href='/' class='btn'>Return to Login</a>");
    html += F("</div></body></html>");
    server.send(200, "text/html", html);
}

//---L=================================================================
//+++M=================================================================
// HTML: NOT FOUND 
//=====================================================================
//~~~~~~~~~~handleNotFound~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleNotFound() {
    String html;
    html.reserve(1500);
    html =  F("<!DOCTYPE html><html><head><meta charset='UTF-8'><title>404 Not Found</title>");
    html += F("<style>body{background-color:#e6f2ff;color:#0000cc;font-family:Arial,sans-serif;text-align:center;padding-top:100px;margin:0;}");
    html += F(".card{background:white;display:inline-block;padding:40px;border-radius:10px;border:2px solid #0000cc;box-shadow:0 4px 10px rgba(0,0,0,0.1);max-width:400px;}");
    html += F("h2{color:#e74c3c;} p{margin:15px 0; font-weight:bold;}</style></head><body>");
    html += F("<div class='card'><h2>404 - Page Not Found</h2>");
    html += F("<p>The page you are looking for does not exist.</p>");
    html += F("<p>Please check the URL and try again.</p>");
    html += F("<a href='/' style='display:inline-block;margin-top:20px;padding:10px 20px;background:#0000cc;color:white;text-decoration:none;border-radius:5px;font-weight:bold;'>Return to Main Menu</a>");
    html += F("</div></body></html>");
    server.send(404, "text/html", html);
}
//---M=================================================================
//+++N=================================================================
// HTML: AUTHENTICATION
//=====================================================================
//~~~~~~~~~~isAuthenticated~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
bool isAuthenticated() {
    // 1. Basic Auth check
    if (!server.hasHeader("Authorization") || !server.authenticate(config.webUser.c_str(), config.webPass.c_str())) {
        server.requestAuthentication(BASIC_AUTH, "ESP32 Control", "Authentication required");
        return false;
    }

    IPAddress remoteIP = server.client().remoteIP();
    unsigned long now = millis();

    // 2. Multi-user Block
    if (currentManagerIP != IPAddress(0,0,0,0) && currentManagerIP != remoteIP) {
        // If the first user has been active in the last 5 mins
        if (now - lastActivityTime < SESSION_TIMEOUT) {
            // REDIRECT to the denied page
            server.sendHeader("Location", "/denied");
            server.send(302, "text/plain", "");
            return false; 
        }
    }

    // 3. Grant access
    currentManagerIP = remoteIP;
    lastActivityTime = now;
    return true;
}
//---N=================================================================

//+++O=================================================================
// HTML: DENIED
//=====================================================================
//~~~~~~~~~~handleDenied~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleDenied() {
    String html;
    html.reserve(2000); // Pre-allocate as per your rule
    
    html =  F("<!DOCTYPE html><html><head><meta charset='UTF-8'><title>Access Denied</title>");
    html += F("<style>body{background-color:#e6f2ff;color:#0000cc;font-family:Arial,sans-serif;text-align:center;padding-top:100px;margin:0;}");
    html += F(".card{background:white;display:inline-block;padding:40px;border-radius:10px;border:2px solid #0000cc;box-shadow:0 4px 10px rgba(0,0,0,0.1);max-width:400px;}");
    html += F("h2{color:#e67e22;} p{margin:15px 0; font-weight:bold;}");
    
    // Unified Button Style (making them both look like the Return button)
    html += F(".btn{display:block; width:100%; box-sizing:border-box; margin-top:15px; padding:12px; border-radius:4px; font-weight:bold; text-decoration:none; border:none; cursor:pointer; font-size:16px;}");
    html += F(".btn-blue{background-color:#0000cc; color:white;}");
    html += F(".btn-red{background-color:#cc0000; color:white;}");
    html += F("</style></head><body>");

    html += F("<div class='card'><h2>⚠️ Access Denied</h2>");
    html += F("<p>Another administrator is active from:</p>");
    html += "<h3>" + currentManagerIP.toString() + "</h3>";
    html += F("<p>Only one session is allowed at a time.</p>");
    
    // Normal Return Button
    html += F("<a href='/' class='btn btn-blue'>Try Again</a>");
    
    // Force Takeover Button
    html += F("<form action='/force_login' method='POST' style='margin:0;'>");
    html += F("<button type='submit' class='btn btn-red'>Force Takeover</button>");
    html += F("</form>");
    
    html += F("</div></body></html>");
    
    server.send(200, "text/html", html); // Using 200 to ensure the browser shows our page
}
//---O=================================================================
//+++P=================================================================
// HTML: FORCELOGIN
//====================================================================
//~~~~~~~~~~handleForceLogin~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleForceLogin() {
    DEBUG_PRINTLN("[AUTH] Force Takeover initiated.");
    currentManagerIP = server.client().remoteIP();
    lastActivityTime = millis();
    server.sendHeader("Location", "/");
    server.send(302, "text/plain", "");
}
//---P=================================================================
//+++Q=================================================================
// HTML: GROUP
//=====================================================================
//~~~~~~~~~~handleViewGroup~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleViewGroup() {
    if (!isAuthenticated()) return;

    String html = ""; 
    html.reserve(4000); 
    html += buildHeader(F("Group Members"));
    
    // 1. Group Name Header (Matching Config Page style)
    html += F("<div class='centered' style='margin-bottom: 10px;'>");
    html += F("<h2 style='color: #0000cc; margin-bottom: 5px;'>");
    html += htmlEscape(units[0].name); // This is the Group Name
    html += F("</h2>");
    html += F("</div>");

    // 2. Centered Table Container
    html += F("<div class='centered' style='max-width: 500px; margin: 0 auto 20px auto;'>");
    html += F("<table style='width:100%; border-collapse: collapse; background-color: #ffffff;'>");
    
    // Headers
    html += F("<tr style='background-color: #f0f0f0; color: #0000cc;'>");
    html += F("<th style='padding:8px; border:1px solid #0000cc; font-size: 0.9rem;'>Unit Name / Identifier</th>");
    html += F("<th style='padding:8px; border:1px solid #0000cc; font-size: 0.9rem;'>Switch ID (MAC)</th>");
    html += F("</tr>");

    bool hasMembers = false;
    for (int i = 0; i < maxGroupMembers; i++) {
        String gMac = groupMembers[i].mac;
        
        if (gMac != "" && gMac != "Unknown") {
            hasMembers = true;
            
            // Logic: Check if MAC belongs to a registered Unit (1-16)
            String displayName = gMac; 
            bool foundInUnits = false;
            
            for (int u = 1; u < maxUnits; u++) {
                if (units[u].mac != "Unknown" && units[u].mac == gMac) {
                    displayName = units[u].name;
                    foundInUnits = true;
                    break;
                }
            }

            html += F("<tr>");
            
            // Identifier Column
            html += F("<td style='padding:8px; border:1px solid #0000cc; font-size: 0.9rem;");
            if (foundInUnits) html += F(" color: #0000cc; font-weight: bold;");
            else html += F(" color: #333;");
            html += F("'>");
            html += htmlEscape(displayName); 
            html += F("</td>");
            
            // Switch ID Column
            html += F("<td style='padding:8px; border:1px solid #0000cc; font-family:monospace; color: #0000cc; font-size: 0.85rem; text-align:center;'>");
            html += gMac;
            html += F("</td>");
            
            html += F("</tr>");
        }
    }

    if (!hasMembers) {
        html += F("<tr><td colspan='2' style='padding:20px; text-align:center; color:#95a5a6; font-size: 0.9rem; font-style:italic;'>No active members in group.</td></tr>");
    }

    html += F("</table>");
    html += F("</div>");

    html += buildFooter();
    server.send(200, "text/html", html);
}
//---Q=================================================================
//+++R=================================================================
// HTML: Revision
//=====================================================================
//~~~~~~~~~~handleRevision~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
void handleRevision() {
    if (!isAuthenticated()) return;
    
    String html = buildHeader(F("System Revision"));
    
    // Use your existing .config-layout to center everything
    html += F("<div class='config-layout'>");
    
    // Use your existing .config-options class, but override width to 650px
    html += F("<div class='config-options' style='width: 650px;'>");
    
//    html += F("<h3 style='text-align:center; margin-bottom:15px;'>Build Details</h3>");
    
    // We use a <pre> tag for the text, matching your blue color scheme
    html += F("<pre style='white-space: pre-wrap; font-family: monospace; font-size: 0.85em; ");
    html += F("color: #0000cc; background: #f0f8ff; padding: 15px; border: 1px solid #0000cc; ");
    html += F("border-radius: 4px; text-align: left;'>");
    
    html += String(FPSTR(REVISION_INFO)); 
    
    html += F("</pre>");
    
    html += F("</div></div>");
    
    html += buildFooter();
    server.send(200, "text/html", html);
}
//---R=================================================================
