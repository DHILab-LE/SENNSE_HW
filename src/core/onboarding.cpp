#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include "config.h"
#include <SPIFFS.h>

namespace
{
// Access point settings used during onboarding.
const char *ONBOARDING_AP_SSID = "SENNSE_CNR_Setup";
const char *ONBOARDING_AP_PASSWORD = "";        // The setup access point is open.
const char *ONBOARDING_WEB_PASSWORD = "sennse"; // Password for the web interface.
const IPAddress ONBOARDING_AP_IP(192, 168, 4, 1);
const IPAddress ONBOARDING_AP_GATEWAY(192, 168, 4, 1);
const IPAddress ONBOARDING_AP_SUBNET(255, 255, 255, 0);

// DNS server for the captive portal.
const byte DNS_PORT = 53;

WebServer webServer(80);
DNSServer dnsServer;
bool onboardingActive = false;
} // namespace

static void handleRoot();
static void handleLogin();
static void handleConfig();
static void handleSave();
static void handleRestart();
static void handleNotFound();
static bool isAuthenticated();
static String generateLoginPage();
static String generateConfigPage();
static String generateSuccessPage();

// Escapes a value for use inside an HTML attribute.
static String htmlEscape(const char *value)
{
    String out;
    for (const char *p = value; p && *p; ++p)
    {
        switch (*p)
        {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&#39;"; break;
        default: out += *p; break;
        }
    }
    return out;
}

static void copyArg(const char *name, char *dest, size_t destSize)
{
    if (!webServer.hasArg(name))
        return;
    strncpy(dest, webServer.arg(name).c_str(), destSize - 1);
    dest[destSize - 1] = '\0';
}

bool onboardingIsActive()
{
    return onboardingActive;
}

// Start onboarding mode.
void startOnboarding()
{
    Serial.println("[ONBOARDING] Starting onboarding mode...");

    // Stop any existing connections
    WiFi.disconnect(true);
    delay(1000);

    // Configure Access Point
    WiFi.mode(WIFI_AP);
    WiFi.softAPConfig(ONBOARDING_AP_IP, ONBOARDING_AP_GATEWAY, ONBOARDING_AP_SUBNET);

    bool apStarted = WiFi.softAP(ONBOARDING_AP_SSID); // No access point password is configured.

    if (apStarted)
    {
        Serial.println("[ONBOARDING] Access point started");
        Serial.println("[ONBOARDING] Setup access point is open");
        Serial.printf("[ONBOARDING] IP Address: %s\n", WiFi.softAPIP().toString().c_str());

        // Start DNS server for captive portal
        dnsServer.start(DNS_PORT, "*", ONBOARDING_AP_IP);

        // Tell the web server to collect Cookie headers
        const char *headerNames[] = {"Cookie"};
        webServer.collectHeaders(headerNames, 1);

        // Configure web server routes
        webServer.on("/", handleRoot);
        webServer.on("/login", HTTP_POST, handleLogin);
        webServer.on("/config", handleConfig);
        webServer.on("/save", HTTP_POST, handleSave);
        webServer.on("/restart", handleRestart);
        webServer.onNotFound(handleNotFound);

        // Start web server
        webServer.begin();
        Serial.println("[ONBOARDING] Web server started on port 80");
        Serial.println("[ONBOARDING] Connect to WiFi network and navigate to http://192.168.4.1");

        onboardingActive = true;
    }
    else
    {
        Serial.println("[ONBOARDING] ERROR: Failed to start Access Point");
        onboardingActive = false;
    }
}

// Stop onboarding mode.
void stopOnboarding()
{
    if (onboardingActive)
    {
        Serial.println("[ONBOARDING] Stopping onboarding mode...");

        webServer.stop();
        dnsServer.stop();
        WiFi.softAPdisconnect(true);

        onboardingActive = false;
        Serial.println("[ONBOARDING] Onboarding mode stopped");
    }
}

// Service the web server while either configuration mode is active.
void handleWebServerLoop()
{
    if (onboardingActive)
    {
        dnsServer.processNextRequest();
    }

    webServer.handleClient();
}

// Validate the session cookie.
static bool isAuthenticated()
{
    const char *cookieValue = "auth=sennse_authenticated";

    bool hasCookie = webServer.hasHeader("Cookie");
    String cookieHeader = hasCookie ? webServer.header("Cookie") : "";
    bool isAuth = hasCookie && cookieHeader.indexOf(cookieValue) != -1;

    return isAuth;
}

static void handleRoot()
{
    if (!isAuthenticated())
    {
        webServer.send(200, "text/html; charset=utf-8", generateLoginPage());
    }
    else
    {
        webServer.send(200, "text/html; charset=utf-8", generateConfigPage());
    }
}

static void handleLogin()
{
    if (webServer.hasArg("password") && webServer.arg("password") == ONBOARDING_WEB_PASSWORD)
    {
        webServer.sendHeader("Set-Cookie", "auth=sennse_authenticated; Path=/");
        webServer.sendHeader("Location", "/config");
        webServer.send(302, "text/plain", "");
    }
    else
    {
        String loginPage = generateLoginPage();
        loginPage.replace("</head>", "<script>alert('Incorrect password! Please try again.');</script></head>");
        webServer.send(200, "text/html; charset=utf-8", loginPage);
    }
}

static void handleConfig()
{
    if (!isAuthenticated())
    {
        webServer.sendHeader("Location", "/");
        webServer.send(302, "text/plain", "");
        return;
    }

    String configHTML = generateConfigPage();

    if (configHTML.length() == 0)
    {
        Serial.println("[ONBOARDING] ERROR: Configuration page generation failed");
        webServer.send(500, "text/plain", "Internal Server Error: Config page generation failed");
        return;
    }

    webServer.send(200, "text/html; charset=utf-8", configHTML);
}

static void handleSave()
{
    if (!isAuthenticated())
    {
        webServer.sendHeader("Location", "/");
        webServer.send(302, "text/plain", "");
        return;
    }

    Serial.println("[ONBOARDING] Saving configuration from web interface...");

    // WiFi configuration
    if (webServer.hasArg("wifi_ssid"))
    {
        strncpy(deviceConfig.wifiSSID, webServer.arg("wifi_ssid").c_str(), sizeof(deviceConfig.wifiSSID) - 1);
        deviceConfig.wifiSSID[sizeof(deviceConfig.wifiSSID) - 1] = '\0';
    }
    if (webServer.hasArg("wifi_password"))
    {
        strncpy(deviceConfig.wifiPassword, webServer.arg("wifi_password").c_str(), sizeof(deviceConfig.wifiPassword) - 1);
        deviceConfig.wifiPassword[sizeof(deviceConfig.wifiPassword) - 1] = '\0';
    }
    // WPA2-Enterprise settings
    if (webServer.hasArg("wifi_auth_mode"))
    {
        deviceConfig.wifiAuthMode = wifiAuthModeFromString(webServer.arg("wifi_auth_mode").c_str());
        Serial.printf("[ONBOARDING] Wi-Fi security: %s\n", wifiAuthModeToString(deviceConfig.wifiAuthMode));
    }
    copyArg("wifi_eap_username", deviceConfig.wifiEapUsername, sizeof(deviceConfig.wifiEapUsername));
    copyArg("wifi_eap_identity", deviceConfig.wifiEapIdentity, sizeof(deviceConfig.wifiEapIdentity));
    if (webServer.hasArg("wifi_ca_remove"))
    {
        removeWifiCaCert();
    }
    else if (webServer.hasArg("wifi_ca_pem"))
    {
        String pem = webServer.arg("wifi_ca_pem");
        pem.trim();
        if (pem.length() > 0)
            saveWifiCaCert(pem + "\n");
    }

    if (webServer.hasArg("static_ip"))
    {
        String staticIPStr = webServer.arg("static_ip");
        staticIPStr.trim();
        if (staticIPStr.length() == 0)
        {
            deviceConfig.staticIP = IPAddress(0, 0, 0, 0); // DHCP
            Serial.println("[ONBOARDING] Static IP cleared; DHCP enabled");
        }
        else
        {
            IPAddress newStaticIP;
            if (newStaticIP.fromString(staticIPStr))
            {
                deviceConfig.staticIP = newStaticIP;
                Serial.println("[ONBOARDING] Static IP updated");
            }
            else
            {
                Serial.println("[ONBOARDING] Invalid static IP address; keeping current setting");
            }
        }
    }

    // ThingsBoard configuration
    if (webServer.hasArg("tb_token"))
    {
        strncpy(deviceConfig.thingsBoardToken, webServer.arg("tb_token").c_str(), sizeof(deviceConfig.thingsBoardToken) - 1);
        deviceConfig.thingsBoardToken[sizeof(deviceConfig.thingsBoardToken) - 1] = '\0';
    }
    if (webServer.hasArg("tb_server"))
    {
        strncpy(deviceConfig.thingsBoardServer, webServer.arg("tb_server").c_str(), sizeof(deviceConfig.thingsBoardServer) - 1);
        deviceConfig.thingsBoardServer[sizeof(deviceConfig.thingsBoardServer) - 1] = '\0';
    }
    if (webServer.hasArg("tb_port"))
    {
        deviceConfig.thingsBoardPort = webServer.arg("tb_port").toInt();
    }
    if (webServer.hasArg("max_message_size"))
    {
        // The field reaches the device since the HTML fix of 27/11/2026: keep
        // the MQTT buffers in a range the client can allocate.
        const long size = webServer.arg("max_message_size").toInt();
        if (size >= 512 && size <= 8192)
            deviceConfig.maxMessageSize = static_cast<uint32_t>(size);
    }

    // LoRaWAN configuration
    deviceConfig.loraEnabled = webServer.hasArg("lora_enabled");
    if (webServer.hasArg("lora_deveui"))
    {
        strncpy(deviceConfig.loraDevEUI, webServer.arg("lora_deveui").c_str(), sizeof(deviceConfig.loraDevEUI) - 1);
        deviceConfig.loraDevEUI[sizeof(deviceConfig.loraDevEUI) - 1] = '\0';
    }
    if (webServer.hasArg("lora_appeui"))
    {
        strncpy(deviceConfig.loraAppEUI, webServer.arg("lora_appeui").c_str(), sizeof(deviceConfig.loraAppEUI) - 1);
        deviceConfig.loraAppEUI[sizeof(deviceConfig.loraAppEUI) - 1] = '\0';
    }
    if (webServer.hasArg("lora_appkey"))
    {
        strncpy(deviceConfig.loraAppKey, webServer.arg("lora_appkey").c_str(), sizeof(deviceConfig.loraAppKey) - 1);
        deviceConfig.loraAppKey[sizeof(deviceConfig.loraAppKey) - 1] = '\0';
    }
    if (webServer.hasArg("lora_appport"))
    {
        int port = webServer.arg("lora_appport").toInt();
        if (port >= 1 && port <= 223)
        {
            deviceConfig.loraAppPort = static_cast<uint8_t>(port);
        }
    }

    // Device behavior toggles
    deviceConfig.bmeCalibrationMode = webServer.hasArg("bme_calibration_mode");
    deviceConfig.externalSensorsEnabled = webServer.hasArg("external_sensors_enabled");
    if (webServer.hasArg("connection_priority"))
    {
        // "1" = ETH→WiFi→LoRa, "0" = ETH→LoRa→WiFi
        deviceConfig.connectionPriority = (webServer.arg("connection_priority") == "1");
    }

    // Timing configuration
    if (webServer.hasArg("sd_log_interval"))
    {
        int interval = webServer.arg("sd_log_interval").toInt();
        if (interval >= 15 && interval <= 3600)
        {
            deviceConfig.baseIntervalSeconds = static_cast<uint32_t>(interval);
        }
    }
    if (webServer.hasArg("data_send_every"))
    {
        int n = webServer.arg("data_send_every").toInt();
        if (n >= 1 && n <= 1000)
        {
            deviceConfig.dataSendEvery = static_cast<uint16_t>(n);
        }
    }
    // LoRaWAN uses the same transmission interval (data_send_every).

    deviceConfig.onboardingCompleted = true;

    // Save configuration
    const bool configSaved = saveConfig();
    if (configSaved)
    {
        Serial.println("[ONBOARDING] Configuration saved successfully");
        webServer.send(200, "text/html; charset=utf-8", generateSuccessPage());
    }
    else
    {
        Serial.println("[ONBOARDING] ERROR: Failed to save configuration");
        webServer.send(500, "text/plain", "Failed to save configuration");
    }
}

static void handleRestart()
{
    webServer.send(200, "text/plain", "Restarting device...");
    delay(1000);
    ESP.restart();
}

static void handleNotFound()
{
    // Redirect all unknown requests to root for captive portal
    webServer.sendHeader("Location", "/");
    webServer.send(302, "text/plain", "");
}

// Generate login page
static String generateLoginPage()
{
    const String mode = "Setup";
    const char *description = "Please enter the setup password to configure your device.";

    String html = R"(
<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>SENNSE CNR )" +
                  mode + R"(</title>
    <style>
        body { 
            font-family: Arial, sans-serif; 
            max-width: 400px; 
            margin: 50px auto; 
            text-align: center;
        }
        h1 { 
            color: #333; 
            margin-bottom: 30px; 
        }
        .logo {
            font-size: 48px;
            margin-bottom: 20px;
        }
        label { 
            display: block; 
            margin-bottom: 10px; 
            font-weight: bold; 
            text-align: left;
        }
        input[type="password"] { 
            width: 100%; 
            padding: 12px; 
            margin-bottom: 20px; 
            border: 1px solid #ccc; 
            border-radius: 4px; 
            box-sizing: border-box; 
            font-size: 16px;
        }
        button { 
            background-color: #4CAF50; 
            color: white; 
            padding: 12px 24px; 
            border: none; 
            border-radius: 4px; 
            cursor: pointer; 
            font-size: 16px; 
            width: 100%; 
        }
        button:hover { 
            background-color: #45a049; 
        }
        .info { 
            background-color: #e7f3ff; 
            border-left: 4px solid #2196F3; 
            padding: 15px; 
            margin-bottom: 20px; 
            text-align: left;
            border-radius: 4px;
        }
    </style>
</head>
<body>
    <div class="container">
        <div class="logo">🔐</div>
        <h1>SENNSE CNR )" +
                  mode + R"(</h1>
        
        <div class="info">
            <strong>Access Required:</strong> )" +
                  description + R"(
            <br><br>
        </div>
        
        <form action="/login" method="POST">
            <label for="password">Password:</label>
            <input type="password" id="password" name="password" required placeholder="Enter password" autofocus>
            
            <button type="submit">🔓 Access )" +
                  mode + R"(</button>
        </form>
    </div>
</body>
</html>
)";
    return html;
}

// Generate configuration web page
static String generateConfigPage()
{
    const String title = "Device Setup";
    const char *welcomeMessage = "Welcome!</strong> Please configure your device settings below. All fields marked with * are required.";

    String html = String(
                      "<!DOCTYPE html>"
                      "<html lang=\"en\">"
                      "<head>"
                      "<meta charset=\"UTF-8\">"
                      "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">"
                      "<title>SENNSE CNR ") +
                  title + String("</title>"
                                 "<style>"
                                 "body { font-family: Arial, sans-serif; max-width: ") +
                  String("600px") + String("; margin: 0 auto; padding: 20px; background:#f5f5f5; }"
                                                                     ".container { background:white; padding:30px; border-radius:10px; box-shadow:0 2px 10px rgba(0,0,0,0.1); }"
                                                                     "h1 { color:#333; text-align:center; margin-bottom:30px; }"
                                                                     ".info { background-color:#e7f3ff; border-left:4px solid #2196F3; padding:12px; border-radius:6px; margin-bottom:20px; }"
                                                                     ".section { margin-bottom:25px; padding:20px; border:1px solid #ddd; border-radius:5px; background:#fafafa; }"
                                                                     ".section h3 { margin-top:0; color:#555; }"
                                                                     "label { display:block; margin-bottom:5px; font-weight:bold; }"
                                                                     "input[type=text], input[type=password], input[type=number] { width:100%; padding:10px; margin-bottom:15px; border:1px solid #ccc; border-radius:4px; box-sizing:border-box; }"
                                                                     "button { background:#4CAF50; color:white; padding:12px 24px; border:none; border-radius:4px; cursor:pointer; font-size:16px; width:") +
                  String("100%") + String("; margin:5px; }"
                                                                               "</style>"
                                                                               "</head>"
                                                                               "<body>"
                                                                               "<div class=\"container\">"
                                                                               "<h1>") +
                  String("🌐") + String(" SENNSE CNR ") + title + String("</h1>"
                                                                                               "<div class=\"info\"><strong>") +
                  welcomeMessage + String("</strong></div>") +
                  String(
                      "<form action=\"/save\" method=\"POST\">"
                      "<div class=\"section\">"
                      "<h3>📶 WiFi Configuration</h3>"
                      "<label for=\"wifi_ssid\">WiFi Network Name (SSID) ") +
                  String("*") + String("</label>"
                                                             "<input type=\"text\" id=\"wifi_ssid\" name=\"wifi_ssid\" ") +
                  String("required") + String(" placeholder=\"Enter WiFi network name\" value=\"") + htmlEscape(deviceConfig.wifiSSID) + String("\">"
                                                                                                                                                                  "<label for=\"wifi_password\">WiFi Password ") +
                  String("*") + String("</label>"
                                                             "<input type=\"password\" id=\"wifi_password\" name=\"wifi_password\" ") +
                  String("required") + String(" placeholder=\"Enter WiFi password\" autocomplete=\"off\" autocapitalize=\"off\" autocorrect=\"off\" spellcheck=\"false\" value=\"") + htmlEscape(deviceConfig.wifiPassword) + String("\">"
                                                                                                                                                                  "<label><input type=\"checkbox\" onclick=\"document.getElementById('wifi_password').type=this.checked?'text':'password'\"> Show password</label><br><br>"
                                                                                                                                                                  "<label for=\"wifi_auth_mode\">Security</label>"
                      "<select id=\"wifi_auth_mode\" name=\"wifi_auth_mode\">") +
                  String("<option value=\"psk\" ") + String(deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_PSK ? "selected" : "") + String(">WPA/WPA2 Personal (shared password)</option>") +
                  String("<option value=\"peap\" ") + String(deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_PEAP ? "selected" : "") + String(">WPA2 Enterprise: PEAP / MSCHAPv2</option>") +
                  String("<option value=\"ttls\" ") + String(deviceConfig.wifiAuthMode == WIFI_AUTH_MODE_TTLS ? "selected" : "") + String(">WPA2 Enterprise: TTLS / MSCHAPv2</option>") +
                  String("</select>"
                      "<small>For Enterprise networks the password above is the account password.</small><br><br>"
                      "<label for=\"wifi_eap_username\">Enterprise username</label>"
                      "<input type=\"text\" id=\"wifi_eap_username\" name=\"wifi_eap_username\" maxlength=\"64\" autocomplete=\"off\" placeholder=\"user@domain (Enterprise only)\" value=\"") +
                  htmlEscape(deviceConfig.wifiEapUsername) + String("\">"
                      "<label for=\"wifi_eap_identity\">Enterprise outer identity (optional)</label>"
                      "<input type=\"text\" id=\"wifi_eap_identity\" name=\"wifi_eap_identity\" maxlength=\"64\" autocomplete=\"off\" placeholder=\"anonymous@domain - empty = username\" value=\"") +
                  htmlEscape(deviceConfig.wifiEapIdentity) + String("\">"
                      "<label for=\"wifi_ca_pem\">RADIUS server CA certificate (PEM, optional): ") +
                  String(SPIFFS.exists(SPIFFS_WIFI_CA_FILE) ? "installed" : "not installed") + String("</label>"
                      "<textarea id=\"wifi_ca_pem\" name=\"wifi_ca_pem\" rows=\"4\" style=\"width:100%;font-family:monospace;font-size:11px;box-sizing:border-box\" placeholder=\"-----BEGIN CERTIFICATE----- ... (leave empty to keep the current one)\"></textarea>"
                      "<label><input type=\"checkbox\" name=\"wifi_ca_remove\"> Remove installed CA certificate</label>"
                      "<small>Without a CA certificate the device cannot verify the network's authentication server.</small><br><br>"
                      "<label for=\"static_ip\">Static IP Address (optional)</label>"
                                                                                                                                                                  "<input type=\"text\" id=\"static_ip\" name=\"static_ip\" placeholder=\"192.168.1.100 - leave empty for DHCP\" value=\"") +
                  deviceConfig.staticIP.toString() + String("\">"
                                                            "<small>Format: xxx.xxx.xxx.xxx (e.g., 192.168.1.100). Leave empty to use DHCP.</small>"
                                                            "</div>"

                                                            "<div class=\"section\">"
                                                            "<h3>☁️ ThingsBoard Configuration</h3>"
                                                            "<label for=\"tb_token\">Device Token ") +
                  String("*") + String("</label>"
                                                             "<input type=\"text\" id=\"tb_token\" name=\"tb_token\" ") +
                  String("required") + String(" placeholder=\"Enter ThingsBoard device token\" value=\"") + String(deviceConfig.thingsBoardToken) + String("\">"
                                                                                                                                                                                 "<label for=\"tb_server\">Server Address</label>"
                                                                                                                                                                                 "<input type=\"text\" id=\"tb_server\" name=\"tb_server\" value=\"") +
                  String(deviceConfig.thingsBoardServer) + String("\" placeholder=\"demo.thingsboard.io\">"
                                                                  "<label for=\"tb_port\">Server Port</label>"
                                                                  "<input type=\"number\" id=\"tb_port\" name=\"tb_port\" value=\"") +
                  String(deviceConfig.thingsBoardPort) + String("\" placeholder=\"1883\">") +
                  String("<label for=\"max_message_size\">Max Message Size (bytes)</label><input type=\"number\" id=\"max_message_size\" name=\"max_message_size\" min=\"512\" max=\"8192\" value=\"") + String(deviceConfig.maxMessageSize) + String("\" placeholder=\"1024\">") +
                  String(
                      "</div>"

                      "<div class=\"section\">"
                      "<h3>📡 LoRaWAN (fallback)</h3>"
                      "<label><input type=\"checkbox\" id=\"lora_enabled\" name=\"lora_enabled\" ") +
                  String(deviceConfig.loraEnabled ? "checked" : "") + String("> Enable LoRa fallback</label>"
                                                                             "<label for=\"lora_deveui\">DevEUI (hex, MSB)</label>"
                                                                             "<input type=\"text\" id=\"lora_deveui\" name=\"lora_deveui\" value=\"") +
                  String(deviceConfig.loraDevEUI) + String("\" placeholder=\"0011223344556677\">"
                                                           "<label for=\"lora_appeui\">AppEUI (JoinEUI, hex, MSB)</label>"
                                                           "<input type=\"text\" id=\"lora_appeui\" name=\"lora_appeui\" value=\"") +
                  String(deviceConfig.loraAppEUI) + String("\" placeholder=\"0000000000000000\">"
                                                           "<label for=\"lora_appkey\">AppKey (hex, MSB)</label>"
                                                           "<input type=\"text\" id=\"lora_appkey\" name=\"lora_appkey\" value=\"") +
                  String(deviceConfig.loraAppKey) + String("\" placeholder=\"00112233445566778899AABBCCDDEEFF\">"
                                                           "<label for=\"lora_appport\">App Port (1-223)</label>"
                                                           "<input type=\"number\" id=\"lora_appport\" name=\"lora_appport\" value=\"") +
                  String(deviceConfig.loraAppPort) + String("\" min=\"1\" max=\"223\" placeholder=\"2\">"
                                                            "</div>"

                                                            "<div class=\"section\">"
                                                            "<h3>🧪 Device Behavior</h3>"
                                                            "<label><input type=\"checkbox\" id=\"bme_calibration_mode\" name=\"bme_calibration_mode\" ") +
                  String(deviceConfig.bmeCalibrationMode ? "checked" : "") + String("> Enable BSEC Calibration State Save/Export</label>"
                                                                                    "<label><input type=\"checkbox\" id=\"external_sensors_enabled\" name=\"external_sensors_enabled\" ") +
                  String(deviceConfig.externalSensorsEnabled ? "checked" : "") + String("> Enable external sensors</label>"
                                                                           "<label for=\"connection_priority\">Connection Priority</label>"
                                                                           "<select id=\"connection_priority\" name=\"connection_priority\">") +
                  String("<option value=\"1\" ") + String(deviceConfig.connectionPriority ? "selected" : "") + String(">ETH → WiFi → LoRa</option>") +
                  String("<option value=\"0\" ") + String(!deviceConfig.connectionPriority ? "selected" : "") + String(">ETH → LoRa → WiFi</option>") +
                  String(
                      "</select>"
                      "</div>"

                      "<div class=\"section\">"
                      "<h3>⏰ Timing Configuration</h3>"
                      "<label for=\"data_send_every\">Data Send Every (base intervals, TB & LoRa)</label>"
                      "<input type=\"number\" id=\"data_send_every\" name=\"data_send_every\" value=\"") +
                  String(deviceConfig.dataSendEvery) + String("\" min=\"1\" max=\"1000\" placeholder=\"2\">"
                                                              "<label for=\"sd_log_interval\">Base Sample/Log Interval (seconds)</label>"
                                                              "<input type=\"number\" id=\"sd_log_interval\" name=\"sd_log_interval\" value=\"") +
                  String(deviceConfig.baseIntervalSeconds) + String("\" min=\"15\" max=\"3600\" placeholder=\"30\">"
                                                                    "</div>"

                                                                    "<button type=\"submit\">💾 Save ") +
                  String("Configuration & Restart</button>") +
                  String(
                      "</form>"
                      "</div>"
                      "</body>"
                      "</html>");

    return html;
}

// Generate success page after configuration is saved
static String generateSuccessPage()
{
    const String title = "Configuration Complete";
    const char *message = "Great! Your SENNSE CNR device has been configured successfully. The device will now restart and begin normal operation.";
    const char *nextSteps = "Please wait while your device restarts...";

    String html = R"(
<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>SENNSE CNR - )" +
                  title + R"(</title>
    <style>
        body { 
            font-family: Arial, sans-serif; 
            max-width: 600px; 
            margin: 0 auto; 
            padding: 20px; 
            background-color: #f5f5f5; 
        }
        .container { 
            background: white; 
            padding: 30px; 
            border-radius: 10px; 
            box-shadow: 0 2px 10px rgba(0,0,0,0.1); 
            text-align: center; 
        }
        h1 { 
            color: #4CAF50; 
            margin-bottom: 20px; 
        }
        .success-icon { 
            font-size: 64px; 
            color: #4CAF50; 
            margin-bottom: 20px; 
        }
        p { 
            color: #666; 
            line-height: 1.6; 
            margin-bottom: 15px; 
        }
        .status { 
            background-color: #e8f5e8; 
            border-left: 4px solid #4CAF50; 
            padding: 15px; 
            margin: 20px 0; 
            text-align: left; 
        }
        .countdown { 
            font-weight: bold; 
            color: #4CAF50; 
            font-size: 18px; 
        }
    </style>
</head>
<body>
    <div class="container">
        <div class="success-icon">✅</div>
        <h1>)" + title +
                  R"(</h1>
        
        <p>)" + message +
                  R"(</p>
        
        <div class="status">
            <strong>📋 Configuration Summary:</strong><br>
            ✓ WiFi credentials updated<br>
            ✓ ThingsBoard settings configured<br>
            ✓ Timing intervals set<br>
            ✓ All settings saved to device
        </div>
        
        <p>)" + nextSteps +
                  R"(</p>
        
        )" + String(R"(
        <div class="countdown">
            Device will restart automatically in <span id="countdown">10</span> seconds...
        </div>
        
        <script>
            let timeLeft = 10;
            const countdownElement = document.getElementById('countdown');
            
            const timer = setInterval(() => {
                timeLeft--;
                countdownElement.textContent = timeLeft;
                
                if (timeLeft <= 0) {
                    clearInterval(timer);
                    countdownElement.textContent = '0';
                    window.location.href = '/restart';
                }
            }, 1000);
        </script>
        )") + R"(
    </div>
</body>
</html>
)";
    return html;
}
