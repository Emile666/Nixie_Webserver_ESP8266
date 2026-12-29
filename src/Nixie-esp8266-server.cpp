/********************************************************************************************
 * This is the ESP8266 Webserver and MQTT client for the Nixie clocks.
 ********************************************************************************************/
#include <ArduinoOTA.h>
#include <Ticker.h>
#include <AsyncMqttClient.h>
#include "Nixie-esp8266-server.h"
#include <ESP8266WiFi.h>
#include <algorithm>

char rs232_buff[BUFLEN];
byte rs232_idx = 0;

// Async MQTT Client setup
AsyncMqttClient mqttClient;
Ticker          mqttReconnectTimer;
char            willTopic[64];
Ticker          mqttPublishTimer;
uint8_t         mqttStep = 0;

AsyncWebServer  server(80); // Webserver setup

// Search for parameter in HTTP POST request
const char* PARAM_INPUT_1 = "ssid";
const char* PARAM_INPUT_2 = "pass";
const char* PARAM_INPUT_3 = "host";
const char* PARAM_INPUT_4 = "mqtt_server";
const char* PARAM_INPUT_5 = "mqtt_port";
const char* PARAM_INPUT_6 = "mqtt_user";
const char* PARAM_INPUT_7 = "mqtt_pass";

// Variables to save values from HTML form
String ssid;
String pass;
String hostname;
String mqttServer;
String mqttPort = "1883"; // Default MQTT port
String mqttUser;
String mqttPass;

struct wifis 
{
  String  name;
  int32_t rssi;
};
wifis wifiList[20]; // List with WiFi stations found
byte  numSsid;      // number of WiFi stations found (max. 20)

// File paths to save input values permanently
const char* ssidPath       = "/ssid.txt";
const char* passPath       = "/pass.txt";
const char* hostPath       = "/host.txt";
const char* mqttServerPath = "/mqtt_server.txt";
const char* mqttPortPath   = "/mqtt_port.txt";
const char* mqttUserPath   = "/mqtt_user.txt";
const char* mqttPassPath   = "/mqtt_pass.txt";

boolean  restart = false;
uint32_t freeRAM = 0;
String   NixieVer = "--"; // Nixie controller version

// Nixie Sensor & Status variables
String nixieTime   = "--:--:--";
bool   nixieDst      = false;
bool   nixieBlanking = false;
float  bmpPressure = 0.0;
float  bmpTemp     = 0.0;
float  dhtHumidity = 0.0;
float  dhtTemp     = 0.0;
float  dhtDewpoint = 0.0;
String blankStart  = "23:00";
String blankEnd    = "07:00";

// State variables (polled via m4, w4, c0..c6)
uint8_t rgbMode     = 0;                     // 0..3 (m0..m3, read via m4)
uint8_t wheelEffect = 0;                     // 0..3 (w0..w3, read via w4)
uint8_t colors[7]   = {7, 7, 7, 7, 7, 7, 7}; // c0..c6 (0..8, read via c0..c6)

//----------------------------------------------------------------------------------
// Helper: Send command to Nixie UART and update local cache
//----------------------------------------------------------------------------------
void sendNixieCommand(String cmd)
{
  cmd.trim();
  if (cmd.length() == 0) return;

  Serial.println(cmd);

  // Update local state immediately for snappy UI feedback
  if (cmd.startsWith("m") && cmd.length() == 2) {
    uint8_t val = cmd.substring(1).toInt();
    if (val <= 3) rgbMode = val;
  }
  else if (cmd.startsWith("w") && cmd.length() == 2) {
    uint8_t val = cmd.substring(1).toInt();
    if (val <= 3) wheelEffect = val;
  }
  else if (cmd.startsWith("c") && cmd.length() >= 4) {
    uint8_t idx = cmd.substring(1, 2).toInt();
    uint8_t col = cmd.substring(3).toInt();
    if (idx <= 6 && col <= 8) colors[idx] = col;
  }
  else if (cmd.startsWith("d4 ") && cmd.length() >= 8) {
    blankStart = cmd.substring(3, 8);
  }
  else if (cmd.startsWith("d5 ") && cmd.length() >= 8) {
    blankEnd = cmd.substring(3, 8);
  }
}

//----------------------------------------------------------------------------------
// Async MQTT functions
//----------------------------------------------------------------------------------
void connectToMqtt(void) 
{
  if (WiFi.status() == WL_CONNECTED && mqttServer != "") 
  {
    Serial.println("# Connecting to MQTT...");
    mqttClient.connect();
  }
}

void sendNextMqttStep(void)
{
  if (!mqttClient.connected()) { mqttStep = 0; return; }
  char topic[64];
  char val[32];

  switch (++mqttStep)
  {
    case 1:
      snprintf(topic, sizeof(topic), "%s/status/pressure", hostname.c_str());
      snprintf(val, sizeof(val), "%.1f", bmpPressure);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 2:
      snprintf(topic, sizeof(topic), "%s/status/temp_bmp", hostname.c_str());
      snprintf(val, sizeof(val), "%.1f", bmpTemp);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 3:
      snprintf(topic, sizeof(topic), "%s/status/humidity", hostname.c_str());
      snprintf(val, sizeof(val), "%.1f", dhtHumidity);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 4:
      snprintf(topic, sizeof(topic), "%s/status/temp_dht", hostname.c_str());
      snprintf(val, sizeof(val), "%.1f", dhtTemp);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 5:
      snprintf(topic, sizeof(topic), "%s/status/dewpoint", hostname.c_str());
      snprintf(val, sizeof(val), "%.1f", dhtDewpoint);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 6:
      snprintf(topic, sizeof(topic), "%s/status/blank_start", hostname.c_str());
      mqttClient.publish(topic, 0, false, blankStart.c_str());
      break;
    case 7:
      snprintf(topic, sizeof(topic), "%s/status/blank_end", hostname.c_str());
      mqttClient.publish(topic, 0, false, blankEnd.c_str());
      break;
    case 8:
      snprintf(topic, sizeof(topic), "%s/status/rgb_mode", hostname.c_str());
      snprintf(val, sizeof(val), "%d", rgbMode);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 9:
      snprintf(topic, sizeof(topic), "%s/status/wheel", hostname.c_str());
      snprintf(val, sizeof(val), "%d", wheelEffect);
      mqttClient.publish(topic, 0, false, val);
      break;
    case 10:
      snprintf(topic, sizeof(topic), "%s/status/time", hostname.c_str());
      mqttClient.publish(topic, 0, false, nixieTime.c_str());
      mqttStep = 0;
      mqttPublishTimer.detach();
      break;
  }
}

void publishNixieData(void) 
{
  if (!mqttClient.connected()) return;
  mqttStep = 0;
  sendNextMqttStep(); // Send step 1 immediately
  mqttPublishTimer.attach_ms(100, sendNextMqttStep); // Send rest every 100ms
}

void publishNixieInfo(void) 
{
  if (!mqttClient.connected()) return;
  char topic[64];
  char val[48];

  snprintf(topic, sizeof(topic), "%s/info/name", hostname.c_str());
  mqttClient.publish(topic, 0, true, hostname.c_str());

  snprintf(topic, sizeof(topic), "%s/info/ip", hostname.c_str());
  snprintf(val, sizeof(val), "%s", WiFi.localIP().toString().c_str());
  mqttClient.publish(topic, 0, true, val);

  snprintf(topic, sizeof(topic), "%s/info/espver", hostname.c_str());
  mqttClient.publish(topic, 0, true, VERSION);

  if (NixieVer != "--") 
  {
    snprintf(topic, sizeof(topic), "%s/info/nixiever", hostname.c_str());
    mqttClient.publish(topic, 0, true, NixieVer.c_str());
  }
}

void onMqttConnect(bool sessionPresent) 
{
  Serial.println("# MQTT connected");
  mqttReconnectTimer.detach();

  mqttClient.publish(willTopic, 0, true, "true");

  // Subscribe to all set topics: <hostname>/set/#
  char subTopic[64];
  snprintf(subTopic, sizeof(subTopic), "%s/set/#", hostname.c_str());
  mqttClient.subscribe(subTopic, 0);

  publishNixieInfo();
}

void onMqttDisconnect(AsyncMqttClientDisconnectReason reason) 
{
  Serial.print("# MQTT disconnected, reason=");
  Serial.println((int)reason);
  if (WiFi.isConnected()) 
  {
    mqttReconnectTimer.once(5, connectToMqtt);
  }
}

// Receives incoming MQTT commands
void onMqttMessage(char* topic, char* payload, AsyncMqttClientMessageProperties properties, size_t len, size_t index, size_t total) 
{
  char msg[32] = "";
  size_t copyLen = (len < sizeof(msg) - 1) ? len : sizeof(msg) - 1;
  memcpy(msg, payload, copyLen);
  msg[copyLen] = '\0';

  String topicStr = String(topic);
  String prefix   = hostname + "/set/";
  if (!topicStr.startsWith(prefix)) return;

  String sub = topicStr.substring(prefix.length());
  String val = String(msg);
  val.trim();

  if (sub == "cmd") {
    // Raw command passthrough (e.g. "m2" or "c0 4")
    sendNixieCommand(val);
  }
  else if (sub == "rgb_mode") {
    int m = val.toInt();
    if (m >= 0 && m <= 3) sendNixieCommand("m" + String(m));
  }
  else if (sub == "wheel") {
    int w = val.toInt();
    if (w >= 0 && w <= 3) sendNixieCommand("w" + String(w));
  }
  else if (sub == "blank_start" && val.length() == 5) {
    sendNixieCommand("d4 " + val);
  }
  else if (sub == "blank_end" && val.length() == 5) {
    sendNixieCommand("d5 " + val);
  }
  else if (sub.startsWith("color_")) {
    int c = val.toInt();
    if (c >= 0 && c <= 8) {
      if (sub == "color_time")     sendNixieCommand("c0 " + String(c));
      if (sub == "color_date")     sendNixieCommand("c1 " + String(c));
      if (sub == "color_temp")     sendNixieCommand("c2 " + String(c));
      if (sub == "color_humidity") sendNixieCommand("c3 " + String(c));
      if (sub == "color_dewpoint") sendNixieCommand("c4 " + String(c));
      if (sub == "color_pressure") sendNixieCommand("c5 " + String(c));
      if (sub == "color_seconds")  sendNixieCommand("c6 " + String(c));
    }
  }
}

//----------------------------------------------------------------------------------
// setup() function for the ESP8266.
//----------------------------------------------------------------------------------
void setup(void)
{
  Serial.begin(57600);
  Serial.print("# \x0F\x1B(B"); // Reset terminal back to standard ASCII

  initFS();

  ssid = readFile(LittleFS, ssidPath);
  pass = readFile(LittleFS, passPath);
  hostname = readFile(LittleFS, hostPath);
  if (hostname == "") hostname = "Nixie-01";

  mqttServer = readFile(LittleFS, mqttServerPath);
  mqttPort   = readFile(LittleFS, mqttPortPath);
  if (mqttPort == "") mqttPort = "1883";
  mqttUser   = readFile(LittleFS, mqttUserPath);
  mqttPass   = readFile(LittleFS, mqttPassPath);

  if (mqttServer != "") 
  {
    snprintf(willTopic, sizeof(willTopic), "%s/online", hostname.c_str());
    mqttClient.onConnect(onMqttConnect);
    mqttClient.onDisconnect(onMqttDisconnect);
    mqttClient.onMessage(onMqttMessage);
    mqttClient.setServer(mqttServer.c_str(), mqttPort.toInt());
    mqttClient.setClientId(hostname.c_str());
    mqttClient.setKeepAlive(30);
    mqttClient.setWill(willTopic, 0, true, "false");
    if (mqttUser != "") 
    {
      mqttClient.setCredentials(mqttUser.c_str(), mqttPass.c_str());
    }
  }

  if (initWiFi())
  {
    normalWebPages();
    ArduinoOTA.setHostname(hostname.c_str());
    ArduinoOTA.begin();   
    connectToMqtt();
  }
  else
  {
    APPages();
  }
  configTime("CET-1CEST,M3.5.0,M10.5.0/3", "pool.ntp.org", "nl.pool.ntp.org");
}

//----------------------------------------------------------------------------------
// Periodic polling of Nixie clock sensors & settings over UART
//----------------------------------------------------------------------------------
void sendCommands(void)
{
  static uint8_t  pollStep = 0;
  static uint32_t nextTick = 2000; // Wait 2s after boot before first poll
  static bool     versionAsked = false;

  if (millis() < nextTick) return;

  // Ask firmware version once at startup
  if (!versionAsked) {
    Serial.println();
    Serial.println("s0");
    versionAsked = true;
    nextTick = millis() + 200;
    return;
  }

  // Poll all Read-only and Read/Set commands
  const char* pollCmds[] = { 
    "d2", "b0", "b1", "b2", "b3", "b4", 
    "d6", "d7", "m4", "w4", 
    "c0", "c1", "c2", "c3", "c4", "c5", "c6" 
  };
  const uint8_t numCmds  = 17;

  if (pollStep < numCmds) {
    Serial.println(pollCmds[pollStep]);
    pollStep++;
    nextTick = millis() + 250; // 250 ms between commands
  }
  else {
    // Full polling cycle complete -> publish to MQTT and wait 10 seconds
    publishNixieData();
    pollStep = 0;
    nextTick = millis() + 10000;
  }
}

//----------------------------------------------------------------------------------
// Executes/parses a single line received via UART from the Nixie clock
//----------------------------------------------------------------------------------
uint8_t execute_single_command(char *s)
{
  if (!s) return 1;

  // Trim leading whitespace
  while (*s == ' ' || *s == '\t') s++;
  size_t len = strlen(s);
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
  {
    s[--len] = '\0';
  }
  if (len < 2) return 1;

  char s2[40];

  // 1. Time sync request from Nixie ("e0")
  if (strcmp(s, "e0") == 0)
  {
    time_t now = time(nullptr);
    struct tm *ptm = localtime(&now);
    if (ptm != NULL && (ptm->tm_year + 1900) >= 2024 && (ptm->tm_year + 1900) <= 2099)
    {
      uint8_t dst = (ptm->tm_isdst > 0) ? 1 : 0;
      snprintf(s2, sizeof(s2), "e0 %02d-%02d-%04d.%02d:%02d:%02d.%01d",
               ptm->tm_mday, ptm->tm_mon + 1, ptm->tm_year + 1900,
               ptm->tm_hour, ptm->tm_min, ptm->tm_sec, dst);
      Serial.println(s2);
    }
    return 0;
  }

  // 2a. Response to d2: "DS3231: Mon 21-12-2026, 21:16:00 dst:0, blanking:0"
  char *ds = strstr(s, "DS3231:");
  if (ds != NULL)
  {
    char *comma = strstr(ds, ", ");
    if (comma != NULL && strlen(comma) >= 10)
    {
      char tbuf[9];
      memcpy(tbuf, comma + 2, 8);
      tbuf[8] = '\0';
      nixieTime = tbuf;
    }
    char *pDst = strstr(ds, "dst:");
    if (pDst != NULL)
    {
      nixieDst = (atoi(pDst + 4) == 1);
    }
    char *pBlank = strstr(ds, "blanking:");
    if (pBlank != NULL)
    {
      nixieBlanking = (atoi(pBlank + 9) == 1);
    }
    return 0;
  }

  // 2b. Alternative Time format: "Time: 15:32:12"
  if (strncmp(s, "Time:", 5) == 0)
  {
    char *p = s + 5;
    while (*p == ' ') p++;
    nixieTime = p;
    return 0;
  }

  // 3. Response to b0: "P: 1022.3 mbar"
  if (strncmp(s, "P:", 2) == 0)
  {
    bmpPressure = (float)atof(s + 2);
    return 0;
  }

  // 4. Response to b1 ("T: 23.5  C") or b3 ("T: 235 E-1  C")
  if (strncmp(s, "T:", 2) == 0)
  {
    float val = (float)atof(s + 2);
    if (strstr(s, "E-1") != NULL)
      dhtTemp = val * 0.1f;
    else
      bmpTemp = val;
    return 0;
  }

  // 5. Response to b2: "H: 562 E-1 %"
  if (strncmp(s, "H:", 2) == 0)
  {
    float val = (float)atof(s + 2);
    dhtHumidity = (strstr(s, "E-1") != NULL) ? (val * 0.1f) : val;
    return 0;
  }

  // 6. Response to b4: "D: 162 E-1  C"
  if (strncmp(s, "D:", 2) == 0)
  {
    float val = (float)atof(s + 2);
    dhtDewpoint = (strstr(s, "E-1") != NULL) ? (val * 0.1f) : val;
    return 0;
  }

  // 7. Response to d6: "Blanking Start: 23:00"
  if (strncmp(s, "Blanking Start:", 15) == 0)
  {
    char *p = s + 15;
    while (*p == ' ') p++;
    blankStart = p;
    return 0;
  }

  // 8. Response to d7: "Blanking End: 07:00"
  if (strncmp(s, "Blanking End:", 13) == 0)
  {
    char *p = s + 13;
    while (*p == ' ') p++;
    blankEnd = p;
    return 0;
  }

  // 9. Response to m4: "m4 3"
  if (strncmp(s, "m4 ", 3) == 0)
  {
    int val = atoi(s + 3);
    if (val >= 0 && val <= 3) rgbMode = (uint8_t)val;
    return 0;
  }

  // 10. Response to w4: "w4 2"
  if (strncmp(s, "w4 ", 3) == 0)
  {
    int val = atoi(s + 3);
    if (val >= 0 && val <= 3) wheelEffect = (uint8_t)val;
    return 0;
  }

  // 11. Response to c0..c6: "c0 7" .. "c6 8"
  if (len >= 4 && s[0] == 'c' && s[1] >= '0' && s[1] <= '6' && s[2] == ' ')
  {
    uint8_t idx = (uint8_t)(s[1] - '0');
    int col = atoi(s + 3);
    if (col >= 0 && col <= 8)
    {
      colors[idx] = (uint8_t)col;
      return 0;
    }
  }

  // 12. Version response to s0
  if (strncmp(s, "s0 ", 3) == 0)
  {
    char *p = s + 3;
    while (*p == ' ') p++;
    NixieVer = p;
    publishNixieInfo();
    return 0;
  }
  if (strncmp(s, "NIXIE", 5) == 0 || strncmp(s, "Nixie", 5) == 0)
  {
    NixieVer = s;
    publishNixieInfo();
    return 0;
  }

  return 1; // Unrecognized line
}

//----------------------------------------------------------------------------------
// Main loop() function
//----------------------------------------------------------------------------------
void loop(void) 
{
  ArduinoOTA.handle();
  if (restart){
    delay(5000);
    ESP.restart();
  }
  
  if (Serial.available() > 0)
  {
    byte c = Serial.read();
    if ((rs232_idx < sizeof(rs232_buff)-1) && (c != '\n'))
    {
      if (c == '\r') // xputc() inserts \r before \n
      {
        rs232_buff[rs232_idx] = '\0';
        execute_single_command(rs232_buff);
        rs232_idx = 0;
      }
      else
      {
        rs232_buff[rs232_idx++] = c;
      }
    }
    else if (c != '\n')
    {
      rs232_idx = 0; // Buffer overflow reset
    }
  }
  else 
  {
    sendCommands();
  }

  freeRAM = system_get_free_heap_size();
}

//----------------------------------------------------------------------------------
// WiFi Manager HTML Processor
//----------------------------------------------------------------------------------
String wifiMgrProcessor(const String& var)
{
  String html;
  if (var == "PLACEHOLDER1")
  {
    html = "";
    for (int i = 0; i < numSsid; i++)
    {
      html += "<option value = \"" + wifiList[i].name + "\">"+ wifiList[i].name + " (" + String(wifiList[i].rssi) + " dBm)</option>";
    }
    html += "</select><BR>";
    return html;
  }
  return String();
}

//----------------------------------------------------------------------------------
// LittleFS helpers
//----------------------------------------------------------------------------------
void initFS(void) 
{
  Serial.print("\n# Mounting LittleFS:");
  if (!LittleFS.begin()) 
       Serial.println("Error.");
  else Serial.println("OK.");
}

String readFile(fs::FS &fs, const char * path)
{
  File file = fs.open(path, "r");
  if (!file || file.isDirectory()) return String();

  String fileContent;
  while (file.available())
  {
    fileContent = file.readStringUntil('\n');
    break;
  }
  file.close();
  fileContent.trim();
  return fileContent;
}

void writeFile(fs::FS &fs, const char * path, const char * message)
{
  File file = fs.open(path, "w");
  if (!file) return;
  file.print(message);
  file.close();
}

//----------------------------------------------------------------------------------
// WiFi initialization
//----------------------------------------------------------------------------------
bool initWiFi(void) 
{
  if (ssid == "" || pass == "") return false;

  WiFi.mode(WIFI_STA);
  WiFi.hostname(hostname);
  WiFi.begin(ssid.c_str(), pass.c_str());
  if (WiFi.waitForConnectResult() != WL_CONNECTED) return false;
  return true;
}

void notFound(AsyncWebServerRequest *request) 
{
  request->send(404, "text/plain", "Not found");
}

//----------------------------------------------------------------------------------
// Normal Webserver endpoints
//----------------------------------------------------------------------------------
void normalWebPages(void) 
{
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(LittleFS, "/index.html", "text/html");
  });

  server.serveStatic("/", LittleFS, "/");

  // Send a Nixie command from the web UI: /cmd?c=m2 or /cmd?c=d4%2023:00
  server.on("/cmd", HTTP_GET, [](AsyncWebServerRequest *request)
  {
    if (request->hasParam("c")) 
    {
      String cmd = request->getParam("c")->value();
      sendNixieCommand(cmd);
      request->send(200, "text/plain", "OK: " + cmd);
    } 
    else 
    {
      request->send(400, "text/plain", "Missing parameter 'c'");
    }
  });

  // Live sensor & settings JSON for index.html
  server.on("/data.json", HTTP_GET, [](AsyncWebServerRequest *request)
  {
    char json[384];
    snprintf(json, sizeof(json),
      "{\"NAME\":\"%s\",\"TIME\":\"%s\",\"DST\":%d,\"BLANK\":%d,\"P\":\"%.1f\",\"TBMP\":\"%.1f\","
      "\"H\":\"%.1f\",\"TDHT\":\"%.1f\",\"DEW\":\"%.1f\","
      "\"BSTART\":\"%s\",\"BEND\":\"%s\",\"RGB\":%d,\"WHEEL\":%d,"
      "\"COL\":[%d,%d,%d,%d,%d,%d,%d],"
      "\"RAM\":\"%u\",\"ESPVER\":\"%s\",\"VER\":\"%s\"}",
      hostname.c_str(), nixieTime.c_str(), nixieDst ? 1 : 0, nixieBlanking ? 1 : 0,
      bmpPressure, bmpTemp,
      dhtHumidity, dhtTemp, dhtDewpoint,
      blankStart.c_str(), blankEnd.c_str(), rgbMode, wheelEffect,
      colors[0], colors[1], colors[2], colors[3], colors[4], colors[5], colors[6],
      freeRAM, VERSION, NixieVer.c_str()
    );
    request->send(200, "application/json", json);
  });

  // Test endpoint to simulate incoming UART responses
  server.on("/test", HTTP_GET, [](AsyncWebServerRequest *request)
  {
    if (request->hasParam("cmd")) 
    {
      String cmd = request->getParam("cmd")->value();
      char buf[BUFLEN];
      cmd.toCharArray(buf, sizeof(buf));
      uint8_t res = execute_single_command(buf);
      request->send(200, "text/plain", "Executed: " + cmd + " (result=" + String(res) + ")");
    } 
    else 
    {
      request->send(400, "text/plain", "Use: /test?cmd=...");
    }
  });
  
  // Save WiFi & MQTT settings form
  server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) 
  {
    int params = request->params();
    for (int i = 0; i < params; i++) 
    {
      AsyncWebParameter* p = request->getParam(i);
      if (p->isPost()) 
      {
        if (p->name() == PARAM_INPUT_1 && p->value() != "") writeFile(LittleFS, ssidPath, p->value().c_str());
        if (p->name() == PARAM_INPUT_2 && p->value() != "") writeFile(LittleFS, passPath, p->value().c_str());
        if (p->name() == PARAM_INPUT_3) 
        {
          hostname = (p->value() == "") ? "Nixie-01" : p->value();
          writeFile(LittleFS, hostPath, hostname.c_str());
        }
        if (p->name() == PARAM_INPUT_4) writeFile(LittleFS, mqttServerPath, p->value().c_str());
        if (p->name() == PARAM_INPUT_5) 
        {
          mqttPort = (p->value() == "") ? "1883" : p->value();
          writeFile(LittleFS, mqttPortPath, mqttPort.c_str());
        }
        if (p->name() == PARAM_INPUT_6) writeFile(LittleFS, mqttUserPath, p->value().c_str());
        if (p->name() == PARAM_INPUT_7) writeFile(LittleFS, mqttPassPath, p->value().c_str());
      }
    }
    restart = true;
    request->send(200, "text/plain", "Saved! ESP8266 is now restarting...");
  });

  server.onNotFound(notFound);
  server.begin();
}

//----------------------------------------------------------------------------------
// Access Point (WiFi-Manager) web-pages
//----------------------------------------------------------------------------------
void APPages(void)
{
    WiFi.softAP("NIXIE-WIFI-MANAGER", NULL);
    
    numSsid = WiFi.scanNetworks();
    if (numSsid > 20) numSsid = 20;

    for (int i = 0; i < numSsid; i++) 
    {
      wifiList[i].name = WiFi.SSID(i);
      wifiList[i].rssi = WiFi.RSSI(i);
    }
    std::sort(wifiList, wifiList + numSsid,[] (const wifis &wifi1, const wifis &wifi2)
    {
      if (wifi1.rssi > wifi2.rssi) return true;
      else if (wifi1.rssi == wifi2.rssi)
      {
        if (wifi1.name > wifi2.name) return true;
      }
      return false;
    });

    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request)
    {
      request->send(LittleFS, "/wifimanager.html", "text/html", false, wifiMgrProcessor);
    });
    
    server.serveStatic("/", LittleFS, "/");
    
    server.on("/", HTTP_POST, [](AsyncWebServerRequest *request) 
    {
      int params = request->params();
      for (int i = 0; i < params; i++)
      {
        AsyncWebParameter* p = request->getParam(i);
        if (p->isPost())
        {
          if (p->name() == PARAM_INPUT_1) writeFile(LittleFS, ssidPath, p->value().c_str());
          if (p->name() == PARAM_INPUT_2) writeFile(LittleFS, passPath, p->value().c_str());
          if (p->name() == PARAM_INPUT_3) 
          {
            hostname = (p->value() == "") ? "Nixie-01" : p->value();
            writeFile(LittleFS, hostPath, hostname.c_str());
          }
          if (p->name() == PARAM_INPUT_4) writeFile(LittleFS, mqttServerPath, p->value().c_str());
          if (p->name() == PARAM_INPUT_5) 
          {
            mqttPort = (p->value() == "") ? "1883" : p->value();
            writeFile(LittleFS, mqttPortPath, mqttPort.c_str());
          }
          if (p->name() == PARAM_INPUT_6) writeFile(LittleFS, mqttUserPath, p->value().c_str());
          if (p->name() == PARAM_INPUT_7) writeFile(LittleFS, mqttPassPath, p->value().c_str());
        }
      }
      restart = true;
      request->send(200, "text/plain", "Done. ESP8266 restarting.");
    });
    server.begin();
}
