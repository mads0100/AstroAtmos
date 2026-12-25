#include <Wire.h>
#include <Adafruit_BMP5xx.h>
#include <Adafruit_SHT4x.h>
#include <TinyGPS++.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_timer.h>

#include <WebServer.h>
#include <Preferences.h>
#include <Update.h>
#include <esp_random.h>

#include "LinkRecovery.h"

// Pure matcher. A UTC label can only select one recent, independently dated edge.
#include <stdint.h>

struct PpsStamp {
  uint32_t sequence;
  int64_t us;
};

enum class PpsMatchResult { Waiting, Matched, Ambiguous };

inline PpsMatchResult matchUtcLabel(const PpsStamp* edges, unsigned count,
                                   int labelSeconds, int64_t receivedUs,
                                   int64_t utcOffsetUs, uint32_t rttUs,
                                   PpsStamp& match, int64_t& phaseUs) {
  unsigned matches = 0;
  for (unsigned i = 0; i < count; ++i) {
    const PpsStamp edge = edges[i];
    const int64_t lag = receivedUs - edge.us;
    if (!edge.sequence || lag < -1300000 || lag > 2200000) {
      continue;
    }
    const int64_t utcUs = edge.us + utcOffsetUs;
    const int64_t wholeSecond = (utcUs + 500000) / 1000000;
    const int64_t phase = utcUs - wholeSecond * 1000000;
    const int64_t absolutePhase = phase < 0 ? -phase : phase;
    if (wholeSecond % 86400 != labelSeconds ||
        absolutePhase + rttUs / 2 > 250000) {
      continue;
    }
    match = edge;
    phaseUs = phase;
    ++matches;
  }
  if (matches == 1) {
    return PpsMatchResult::Matched;
  }
  return matches ? PpsMatchResult::Ambiguous : PpsMatchResult::Waiting;
}

struct SiteAngle {
  double degrees;
  unsigned resolutionTenths;
};
bool parseSiteAngle(const String& reply, bool longitude, SiteAngle& angle);
bool parseSiteElevation(const String& reply, double& elevation);
constexpr unsigned siteUltraPrecisionTenths = 1;

Adafruit_BMP5xx pressureSensor;
Adafruit_SHT4x airSensor;
TinyGPSPlus gps;
TinyGPSCustom gpTime(gps, "GPRMC", 1);
TinyGPSCustom gpValidity(gps, "GPRMC", 2);
TinyGPSCustom gnTime(gps, "GNRMC", 1);
TinyGPSCustom gnValidity(gps, "GNRMC", 2);
TinyGPSCustom gpFixType(gps, "GPGSA", 2);
TinyGPSCustom gnFixType(gps, "GNGSA", 2);

WebServer statusServer(80);
bool wifiWasConnected = false;
char latestReport[256] = "Waiting for the first sensor report...";

constexpr uint32_t maxWeatherSampleAgeMs = 15000;
constexpr uint32_t weatherSampleIntervalMs = 1000;
constexpr uint32_t weatherFailureRetryMs = 5000;
constexpr unsigned weatherWindowSize = 60;
constexpr double weatherTemperatureThreshold = 0.1;
constexpr double weatherPressureThreshold = 5.0;
double weatherAirWindow[weatherWindowSize];
double weatherPressureWindow[weatherWindowSize];
double weatherAirSum;
double weatherPressureSum;
unsigned weatherWindowCursor;
bool weatherWindowReady;
bool weatherVerified;
double lastVerifiedAir;
double lastVerifiedPressure;
bool lastWeatherAttemptPassed;
uint32_t lastAutoWeatherAttempt = 0;
String autoWeatherReport = "Waiting for the first sensor sample.";
double latestAirC;
double latestPressureHpa;
uint32_t weatherSampleAt;
bool weatherSampleValid = false;

bool pressureReady;
bool airReady;
portMUX_TYPE ppsLock = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t ppsEdges = 0;
volatile uint32_t ppsRawRises = 0;
volatile uint32_t ppsBadWidth = 0;
volatile uint32_t ppsTooClose = 0;
volatile uint32_t ppsLastWidthUs = 0;
int64_t ppsPendingRiseUs = 0;
int64_t ppsLastAcceptedRiseUs = 0;
constexpr int64_t ppsMinimumHighUs = 20000;
constexpr int64_t ppsMaximumHighUs = 500000;
constexpr int64_t ppsMinimumSpacingUs = 750000;
constexpr unsigned ppsHistorySize = 6;
PpsStamp ppsHistory[ppsHistorySize] = {};

void ARDUINO_ISR_ATTR onPps() {
  const int64_t now = esp_timer_get_time();
  const bool high = digitalRead(D3) == HIGH;
  portENTER_CRITICAL_ISR(&ppsLock);
  if (high) {
    ++ppsRawRises;
    ppsPendingRiseUs = now;
  } else if (ppsPendingRiseUs) {
    const int64_t rise = ppsPendingRiseUs;
    const int64_t width = now - rise;
    ppsPendingRiseUs = 0;
    if (width < ppsMinimumHighUs || width > ppsMaximumHighUs) {
      ++ppsBadWidth;
    } else if (ppsLastAcceptedRiseUs && rise - ppsLastAcceptedRiseUs < ppsMinimumSpacingUs) {
      ++ppsTooClose;
    } else {
      ppsLastAcceptedRiseUs = rise;
      ppsLastWidthUs = static_cast<uint32_t>(width);
      const uint32_t sequence = ++ppsEdges;
      PpsStamp& edge = ppsHistory[(sequence - 1) % ppsHistorySize];
      edge.us = rise;  // Qualify on the falling edge; timestamp the rising edge.
      edge.sequence = sequence;
    }
  }
  portEXIT_CRITICAL_ISR(&ppsLock);
}

Preferences settings;
String adminPassword;
constexpr char setupDefault[] = "astroatmos";
bool isSetupClient();
String formToken;
char weatherFields = '3';  // Bit mask: temperature 1, pressure 2.
char clockPolicy = '0';    // 0 compare only, 1 correct while parked.
char clockSource = '0';    // 0 auto, 1 NTP, 2 GPS/PPS.
uint16_t clockThresholdMs = 100;
String configuredNtp = "162.159.200.1";
uint32_t outputRevision = 0;
bool isSetupClient();
void registerOutputsPage();

bool readOutputSettings(const String& record) {
  const int split = record.indexOf(',', 4);
  if (record.length() < 11 || record[3] != ',' || split < 5 ||
      record[0] < '0' || record[0] > '3' ||
      record[1] < '0' || record[1] > '1' ||
      record[2] < '0' || record[2] > '2') {
    return false;
  }
  unsigned threshold = 0;
  for (int i = 4; i < split; ++i) {
    const char digit = record[i];
    if (digit < '0' || digit > '9') {
      return false;
    }
    threshold = threshold * 10 + digit - '0';
    if (threshold > 1000) {
      return false;
    }
  }
  IPAddress server;
  const String address = record.substring(split + 1);
  if (!threshold || !server.fromString(address) || server.toString() != address ||
      server[0] == 0 || server[0] == 127 || server[0] >= 224) {
    return false;
  }
  weatherFields = record[0];
  clockPolicy = record[1];
  clockSource = record[2];
  clockThresholdMs = threshold;
  configuredNtp = address;
  return true;
}

String mountHost = "0.0.0.0";
uint16_t mountPort = 3490;
char operatingMode = '0';  // 0: sensors only, 1: read-only, 2: emulator test, 3: live weather
bool uploadAuthorized;
bool uploadCredentialsOk;
bool uploadStarted;
bool uploadSucceeded;
bool restartPending;
uint32_t restartAt;

String randomToken() {
  char token[33];
  snprintf(token, sizeof(token), "%08lx%08lx%08lx%08lx",
           static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()),
           static_cast<unsigned long>(esp_random()));
  return String(token);
}

bool parseTarget(const String& record, String& host, uint16_t& port, char& mode) {
  const int first = record.indexOf(',');
  const int second = record.indexOf(',', first + 1);
  if (first <= 0 || second <= first + 1 || second != record.length() - 2) {
    return false;
  }
  const String address = record.substring(0, first);
  IPAddress ip;
  if (!ip.fromString(address) || ip.toString() != address || ip[0] == 0 ||
      ip[0] == 127 || ip[0] >= 224) {
    return false;
  }
  const String portText = record.substring(first + 1, second);
  unsigned long portValue = 0;
  for (unsigned int i = 0; i < portText.length(); ++i) {
    const char digit = portText[i];
    if (digit < '0' || digit > '9') {
      return false;
    }
    portValue = portValue * 10 + digit - '0';
    if (portValue > 65535) {
      return false;
    }
  }
  const char selection = record[second + 1];
  if (portValue == 0 || selection < '0' || selection > '4') {
    return false;
  }
  if (selection == '2' && portValue != 10002) {
    return false;
  }
  host = address;
  port = static_cast<uint16_t>(portValue);
  mode = selection;
  return true;
}


String readEmulatorField(WiFiClient& client, const char* command) {
  client.print(command);
  String reply;
  const uint32_t started = millis();

  while (millis() - started < 500 && reply.length() < 256) {
    const int byte = client.read();
    if (byte == '#') {
      return reply.length() ? reply : String("Empty reply");
    }
    if (byte >= 0) {
      reply += static_cast<char>(byte);
    } else if (!client.connected()) {
      break;
    } else {
      delay(1);
    }
  }

  return "No complete reply";
}

String cachedMountReport;
uint32_t lastMountAttempt = 0;
uint32_t lastMountSuccess = 0;
bool lastMountPollOk = false;
float polledMountTemp;
float polledMountPressure;
uint32_t healthSitePollAt;
uint32_t healthSiteRevision;
bool healthSiteValid;
bool healthElevationValid;
SiteAngle healthSiteLat{}, healthSiteLon{};
double healthSiteElevation;

void pollMount() {
  lastMountAttempt = millis();
  lastMountPollOk = false;

  WiFiClient client;
  if (!client.connect(mountHost.c_str(), mountPort, 500)) {
    return;
  }

  const String product = readEmulatorField(client, ":GVP#");
  const String firmware = readEmulatorField(client, ":GVN#");
  const String mountInfo = readEmulatorField(client, ":Ginfo#");
  const String refractionTemp = readEmulatorField(client, ":GRTMP#");
  const String refractionPressure = readEmulatorField(client, ":GRPRS#");

  int mountStatus = -1;
  int slewFlag = -1;
  const int fieldsRead = sscanf(
      mountInfo.c_str(),
      "%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%d,%d",
      &mountStatus, &slewFlag);

  float mountTemp;
  float mountPressure;
  if (product.length() == 0 || product == "Empty reply" ||
      product == "No complete reply" ||
      firmware.length() == 0 || firmware == "Empty reply" ||
      firmware == "No complete reply" ||
      fieldsRead != 2 || (slewFlag != 0 && slewFlag != 1) ||
      sscanf(refractionTemp.c_str(), "%f", &mountTemp) != 1 ||
      sscanf(refractionPressure.c_str(), "%f", &mountPressure) != 1) {
    return;
  }

  String report = operatingMode == '2' ? "Emulator product: " : "Mount product: ";
  report += product;
  report += operatingMode == '2' ? "\nEmulator firmware: " : "\nMount firmware: ";
  report += firmware;
  report += "\nMount status code: ";
  report += String(mountStatus);
  report += "\nSlewing: ";
  report += (slewFlag == 1 ? "Yes" : "No");
  report += "\nRefraction temperature: ";
  report += String(mountTemp, 1);
  report += " C\nRefraction pressure: ";
  report += String(mountPressure, 1);
  report += " hPa\n";

  polledMountTemp = mountTemp;
  polledMountPressure = mountPressure;
  if (operatingMode != '2' &&
      (!healthSitePollAt || healthSiteRevision != outputRevision ||
       millis() - healthSitePollAt >= 60000)) {
    healthSitePollAt = millis();
    healthSiteRevision = outputRevision;
    healthSiteValid = false;
    healthElevationValid = false;
    // U2 has no reply and applies only to this connection.
    if (client.print(":U2#") == 4) {
      const bool latOk = parseSiteAngle(readEmulatorField(client, ":Gt#"), false, healthSiteLat);
      const bool lonOk = parseSiteAngle(readEmulatorField(client, ":Gg#"), true, healthSiteLon);
      healthSiteValid = latOk && lonOk;
      healthElevationValid = parseSiteElevation(readEmulatorField(client, ":Gev#"), healthSiteElevation);
    }
  }
  cachedMountReport = report;
  lastMountSuccess = millis();
  lastMountPollOk = true;
}

String mountPageText() {
  if (operatingMode == '0') {
    return "Mount polling disabled (sensors-only mode).";
  }
  if (cachedMountReport.length() == 0) {
    return lastMountAttempt == 0
        ? "Mount: waiting for first poll"
        : "Mount: offline | no successful poll yet";
  }

  const uint32_t ageSeconds = (millis() - lastMountSuccess) / 1000;
  String text = (lastMountPollOk && ageSeconds < 25)
      ? "Mount: current"
      : "Mount: STALE";
  text += " | Last successful poll: ";
  text += String(ageSeconds);
  text += " s ago\n\n";
  text += cachedMountReport;
  return text;
}

constexpr int ackTimeout = -1;
constexpr int ackDisconnected = -2;

int waitForSetterAck(WiFiClient& client, uint32_t started) {
  while (millis() - started < 500) {
    const int reply = client.read();
    if (reply >= 0) {
      return reply;
    }
    if (!client.connected()) {
      return ackDisconnected;
    }
    delay(1);
  }
  return ackTimeout;
}

int readSetterAck(WiFiClient& client, const char* command) {
  client.print(command);
  return waitForSetterAck(client, millis());
}

bool sendWeatherTestWrite(WiFiClient& client, const char* command) {
  return readSetterAck(client, command) == '1';
}

String describeSetterAck(int ack) {
  if (ack == ackTimeout) {
    return "timeout waiting for acknowledgment";
  }
  if (ack == ackDisconnected) {
    return "connection closed before acknowledgment";
  }
  if (ack == '1') {
    return "accepted (1)";
  }
  if (ack == '0') {
    return "rejected (0)";
  }
  char detail[32];
  snprintf(detail, sizeof(detail), "unexpected byte 0x%02X", static_cast<unsigned>(ack));
  return String(detail);
}

bool weatherReadbackMatches(const String& reply, long tenths) {
  const char* start = reply.c_str();
  char* end = nullptr;
  const float value = strtof(start, &end);
  return end != start && *end == '\0' && isfinite(value) &&
         fabsf(value - tenths / 10.0f) < 0.01f;
}

bool mountReadyForWeather(WiFiClient& client) {
  const String info = readEmulatorField(client, ":Ginfo#");
  int status = -1;
  int slew = -1;
  return sscanf(info.c_str(), "%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%d,%d",
                &status, &slew) == 2 && slew == 0 && (status == 0 || status == 5);
}


int updateMountWeather(String& result) {
  const bool live = operatingMode == '3';
  const unsigned fields = live ? weatherFields - '0' : 3;
  if (!live && (operatingMode != '2' || mountPort != 10002)) {
    result = "Weather writes disabled in this mode.\n";
    return 403;
  }
  if (!weatherSampleValid) {
    result = "Writes blocked: invalid sensor pair\n";
    return 409;
  }
  if (millis() - weatherSampleAt >= maxWeatherSampleAgeMs) {
    result = "Writes blocked: stale sensor pair\n";
    return 409;
  }

  const long tempTenths = lround(latestAirC * 10.0);
  const long pressureTenths = lround(latestPressureHpa * 10.0);
  const long tempMagnitude = labs(tempTenths);
  char tempCommand[20];
  char pressureCommand[20];
  snprintf(tempCommand, sizeof(tempCommand), ":SRTMP%c%03ld.%ld#",
           tempTenths < 0 ? '-' : '+', tempMagnitude / 10, tempMagnitude % 10);
  snprintf(pressureCommand, sizeof(pressureCommand), ":SRPRS%04ld.%ld#",
           pressureTenths / 10, pressureTenths % 10);

  WiFiClient client;
  if (!client.connect(mountHost.c_str(), mountPort, 500)) {
    result = live ? "Mount offline\n" : "Weather fixture offline\n";
    return 503;
  }

  const String product = readEmulatorField(client, ":GVP#");
  const bool correctTarget = live ? product.equalsIgnoreCase("10micron GM1000HPS")
                                  : product == "AstroAtmos weather fixture";
  if (!correctTarget) {
    result = "Writes blocked: target identity mismatch\n";
    return 409;
  }

  if (live && !mountReadyForWeather(client)) {
    result = "Writes deferred: mount must report tracking or parked, with no slew\n";
    return 409;
  }
  if (millis() - weatherSampleAt >= maxWeatherSampleAgeMs) {
    result = "Writes blocked: stale sensor pair\n";
    return 409;
  }

  const bool sendTemperature = fields & 1;
  const bool sendPressure = fields & 2;
  char pairedCommand[40];
  const int length = snprintf(pairedCommand, sizeof(pairedCommand), "%s%s",
                              sendPressure ? pressureCommand : "",
                              sendTemperature ? tempCommand : "");
  if (length <= 0 || length >= static_cast<int>(sizeof(pairedCommand)) ||
      client.write(reinterpret_cast<const uint8_t*>(pairedCommand), length) !=
          static_cast<size_t>(length)) {
    result = "FAIL: weather command was not fully sent\n";
    return 502;
  }
  const uint32_t ackStarted = millis();
  const int pressureAck = sendPressure ? waitForSetterAck(client, ackStarted) : 0;
  const int tempAck = sendTemperature ? waitForSetterAck(client, ackStarted) : 0;
  const String temperature = readEmulatorField(client, ":GRTMP#");
  const String pressure = readEmulatorField(client, ":GRPRS#");
  const bool passed = (!sendTemperature ||
                      (tempAck == '1' && weatherReadbackMatches(temperature, tempTenths))) &&
                      (!sendPressure ||
                      (pressureAck == '1' && weatherReadbackMatches(pressure, pressureTenths)));

  result = passed ? "PASS\n" : "FAIL: selected weather values were not fully verified\n";
  result += "Requested: ";
  result += pairedCommand;
  result += "\nPressure setter: " + (sendPressure ? describeSetterAck(pressureAck) : String("disabled"));
  result += "\nTemperature setter: " + (sendTemperature ? describeSetterAck(tempAck) : String("disabled"));
  result += "\n";
  result += "Temperature readback: ";
  result += temperature;
  result += " C\nPressure readback: ";
  result += pressure;
  result += " hPa\n";
  return passed ? 200 : 502;
}

void registerOutputsPage() {
  if (!adminPassword.length()) {
    return;
  }
  statusServer.on("/outputs", HTTP_GET, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network first.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");
    String page = F("<!doctype html><meta name='viewport' content='width=device-width'>"
                    "<title>AstroAtmos Outputs</title><body style='font:1rem system-ui;margin:2rem'>"
                    "<h1>Mount outputs</h1><p><a href='/settings'>Settings</a> | "
                    "<a href='/timing'>Timing results</a></p>"
                    "<p>Select Push to mount in Settings to allow the outputs below.</p>"
                    "<form method='post' action='/outputs'>"
                    "<p><label>Weather fields <select name='weather'>");
    const char* weatherLabels[] = {"Off", "Temperature only", "Pressure only", "Temperature and pressure"};
    for (int i = 0; i < 4; ++i) {
      page += "<option value='" + String(i) + "'" +
              (weatherFields == '0' + i ? " selected>" : ">") + weatherLabels[i] + "</option>";
    }
    page += F("</select></label></p><p><label>Clock policy <select name='policy'>");
    page += clockPolicy == '0' ? "<option value='0' selected>Compare only</option><option value='1'>Correct when parked</option>"
                               : "<option value='0'>Compare only</option><option value='1' selected>Correct when parked</option>";
    page += F("</select></label></p><p><label>Time source <select name='source'>");
    const char* sourceLabels[] = {"Auto (GPS/PPS, then NTP)", "NTP only", "GPS/PPS only"};
    for (int i = 0; i < 3; ++i) {
      page += "<option value='" + String(i) + "'" +
              (clockSource == '0' + i ? " selected>" : ">") + sourceLabels[i] + "</option>";
    }
    page += F("</select></label></p><p><label>Correction threshold (ms) "
              "<input name='threshold' type='number' min='1' max='1000' required value='");
    page += String(clockThresholdMs);
    page += F("'></label></p><p><label>NTP server IPv4 <input name='ntp' required value='");
    page += configuredNtp;
    page += F("'></label></p><input type='hidden' name='token' value='");
    page += formToken;
    page += F("'><p><button>Save outputs</button></p></form></body>");
    statusServer.send(200, "text/html", page);
  });
  statusServer.on("/outputs", HTTP_POST, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network first.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    if (statusServer.arg("token") != formToken) {
      statusServer.send(403, "text/plain", "Refresh Settings and try again.\n");
      return;
    }
    const String old = String(weatherFields) + String(clockPolicy) + String(clockSource) +
                       "," + String(clockThresholdMs) + "," + configuredNtp;
    const String record = statusServer.arg("weather") + statusServer.arg("policy") +
                          statusServer.arg("source") + "," + statusServer.arg("threshold") +
                          "," + statusServer.arg("ntp");
    if (!readOutputSettings(record)) {
      statusServer.send(400, "text/plain", "Invalid output settings.\n");
      return;
    }
    if (settings.putString("outputs", record) != record.length()) {
      readOutputSettings(old);
      statusServer.send(500, "text/plain", "Outputs were not saved.\n");
      return;
    }
    ++outputRevision;
    weatherVerified = false;
    lastAutoWeatherAttempt = 0;
    lastWeatherAttemptPassed = false;
    statusServer.sendHeader("Location", "/settings");
    statusServer.send(303, "text/plain", "Outputs saved.\n");
  });
}


void registerSettings() {
  if (!settings.begin("astroatmos", false)) {
    Serial.println("Settings storage unavailable. Sensors-only mode.");
    return;
  }
  adminPassword = settings.getString("admin", "");
  if (adminPassword.length() < 12 || adminPassword.length() > 63) {
    adminPassword = randomToken();
    if (settings.putString("admin", adminPassword) != adminPassword.length()) {
      adminPassword = "";
      Serial.println("Could not save administrator password. Settings disabled.");
      return;
    }
  }
  formToken = randomToken();
  readOutputSettings(settings.getString("outputs", ""));
  parseTarget(settings.getString("target", ""), mountHost, mountPort, operatingMode);
  Serial.print("Settings login: admin / ");
  Serial.println(adminPassword);

  statusServer.on("/settings", HTTP_GET, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network to open Settings.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");
    String page = F("<!doctype html><meta name='viewport' content='width=device-width'>"
                    "<title>AstroAtmos Settings</title>"
                    "<body style='font:1rem system-ui;margin:2rem;max-width:42rem'>"
                    "<h1>AstroAtmos settings</h1><p><a href='/'>Dashboard</a></p>"
                    "<form method='post' action='/settings'>"
                    "<label>Mount IPv4 address <input name='host' required value='");
    page += mountHost;
    page += F("'></label><p><label>TCP port <input name='port' type='number' "
              "min='1' max='65535' required value='");
    page += String(mountPort);
    page += F("'></label></p><label>Operating mode <select name='mode'>");
    const char* labels[] = {"Sensors only", "Mount read-only", "Emulator weather test", "Push to mount", "Site commissioning"};
    for (int i = 0; i < 5; ++i) {
      page += "<option value='" + String(i) + "'";
      if (operatingMode == '0' + i) {
        page += " selected";
      }
      page += ">" + String(labels[i]) + "</option>";
    }
    page += F("</select></label><input type='hidden' name='token' value='");
    page += formToken;
    page += F("'><p><button>Save settings</button></p></form>"
              "<h2>Change admin password</h2>"
              "<form method='post' action='/settings/password'>"
              "<p><label>Current password <input type='password' name='current' "
              "autocomplete='current-password' required></label></p>"
              "<p><label>New password <input type='password' name='password' "
              "autocomplete='new-password' minlength='12' maxlength='63' required></label></p>"
              "<p><label>Confirm new password <input type='password' name='confirm' "
              "autocomplete='new-password' minlength='12' maxlength='63' required></label></p>"
              "<input type='hidden' name='token' value='");
    page += formToken;
    page += F("'><button>Change password</button></form>"
              "<h2>Firmware update</h2>"
              "<p>Upload the application .bin compiled for XIAO ESP32-C3.</p>"
              "<form method='post' enctype='multipart/form-data' action='/update?token=");
    page += formToken;
    page += F("'><label>Firmware <input type='file' name='firmware' accept='.bin' required>"
              "</label><p><button>Upload firmware</button></p></form>"
              "<h2>GPS / PPS timing</h2><form method='post' action='/timing/start'>"
              "<label>NTP server IPv4 <input name='ntp' value='162.159.200.1' required></label>"
              "<input type='hidden' name='token' value='");
    page += formToken;
    page += F("'><p><button>Start timing diagnostic</button> "
              "<a href='/timing'>View results</a></p></form></body>");
    statusServer.send(200, "text/html", page);
  });

  statusServer.on("/settings", HTTP_POST, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network to change mount settings.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    if (statusServer.arg("token") != formToken) {
      statusServer.send(403, "text/plain", "Reload settings and try again.\n");
      return;
    }
    const String record = statusServer.arg("host") + "," +
                          statusServer.arg("port") + "," + statusServer.arg("mode");
    String host;
    uint16_t port;
    char mode;
    if (!parseTarget(record, host, port, mode)) {
      statusServer.send(400, "text/plain", "Check address, port, and mode. Emulator mode uses port 10002.\n");
      return;
    }
    if (settings.putString("target", record) != record.length()) {
      statusServer.send(500, "text/plain", "Could not save settings.\n");
      return;
    }
    ++outputRevision;
    mountHost = host;
    mountPort = port;
    operatingMode = mode;
    cachedMountReport = "";
    lastMountAttempt = 0;
    lastMountSuccess = 0;
    lastMountPollOk = false;
    lastAutoWeatherAttempt = 0;
    weatherVerified = false;
    lastWeatherAttemptPassed = false;
    autoWeatherReport = "Waiting for the first sensor sample.";
    statusServer.sendHeader("Location", "/");
    statusServer.send(303, "text/plain", "Settings saved.\n");
  });

  statusServer.on("/settings/password", HTTP_POST, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network to change the admin password.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    if (statusServer.arg("token") != formToken ||
        statusServer.arg("current") != adminPassword) {
      statusServer.send(403, "text/plain", "Current password or form token is incorrect.\n");
      return;
    }
    const String newPassword = statusServer.arg("password");
    if (newPassword.length() < 12 || newPassword.length() > 63 ||
        newPassword != statusServer.arg("confirm")) {
      statusServer.send(400, "text/plain", "Enter matching passwords of 12 to 63 characters.\n");
      return;
    }
    if (settings.putString("admin", newPassword) != newPassword.length()) {
      statusServer.send(500, "text/plain", "Could not save the new password.\n");
      return;
    }
    adminPassword = newPassword;
    formToken = randomToken();
    statusServer.sendHeader("Cache-Control", "no-store");
    statusServer.send(200, "text/html",
        "<!doctype html><title>AstroAtmos</title><p>Password changed.</p>"
        "<p><a href='/settings'>Sign in again with your new password</a></p>");
  });

  statusServer.on("/update", HTTP_POST, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join the home network to update firmware.\n");
      return;
    }
    if (!uploadCredentialsOk) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    if (!uploadAuthorized) {
      statusServer.send(403, "text/plain", "Reload Settings to renew the upload form, then try again.\n");
      return;
    }
    if (!uploadSucceeded) {
      statusServer.send(400, "text/plain", "Update failed. Current firmware is still running.\n");
      return;
    }
    statusServer.send(200, "text/plain", "Update accepted. AstroAtmos is rebooting.\n");
    restartAt = millis();
    restartPending = true;
  }, []() {
    HTTPUpload& upload = statusServer.upload();
    switch (upload.status) {
      case UPLOAD_FILE_START:
        uploadCredentialsOk = !isSetupClient() &&
                              statusServer.authenticate("admin", adminPassword.c_str());
        uploadAuthorized = uploadCredentialsOk && !restartPending &&
                           statusServer.arg("token") == formToken;
        uploadSucceeded = false;
        uploadStarted = uploadAuthorized && upload.filename.endsWith(".bin") &&
                        Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH);
        break;
      case UPLOAD_FILE_WRITE:
        if (uploadStarted && Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
          Update.abort();
          uploadStarted = false;
        }
        break;
      case UPLOAD_FILE_END:
        uploadSucceeded = uploadStarted && Update.end(true);
        if (uploadStarted && !uploadSucceeded) {
          Update.abort();
        }
        uploadStarted = false;
        break;
      case UPLOAD_FILE_ABORTED:
        if (uploadStarted) {
          Update.abort();
        }
        uploadStarted = false;
        uploadSucceeded = false;
        break;
      default:
        break;
    }
  });
}


String setupSsid;
constexpr uint32_t setupWindowMs = 300000;
constexpr uint32_t wifiRecoveryDelayMs = 60000;
uint32_t setupOpenedAt;
uint32_t wifiOfflineAt;
bool recoveryOffered = false;
LinkRecovery linkRecovery;
String candidateAdminPassword;
String savedNetwork;
String candidateNetwork;
String wifiNotice = "Ready.";
bool provisioningAp = false;
bool pendingNetwork = false;
bool tryingNetwork = false;
uint32_t networkTimer = 0;
uint32_t bootHeldAt = 0;
bool bootHandled = false;

bool validNetwork(const String& record) {
  int split = record.indexOf('\n');
  if (split < 1 || split > 32 || record.indexOf('\n', split + 1) >= 0 ||
      record.indexOf('\r') >= 0) {
    return false;
  }
  unsigned int size = record.length() - split - 1;
  return size == 0 || (size >= 8 && size <= 63);
}

void connectNetwork(const String& record) {
  int split = record.indexOf('\n');
  String ssid = record.substring(0, split);
  String password = record.substring(split + 1);
  WiFi.disconnect(false, false);
  WiFi.begin(ssid.c_str(), password.length() ? password.c_str() : nullptr);
}

void openSetupNetwork() {
  if (provisioningAp || !adminPassword.length()) {
    return;
  }
  WiFi.mode(WIFI_AP_STA);
  provisioningAp = WiFi.softAP(setupSsid.c_str(), setupDefault);
  if (provisioningAp) {
    setupOpenedAt = millis();
    Serial.print("Setup network: ");
    Serial.println(setupSsid);
    Serial.print("Setup password: ");
    Serial.println(setupDefault);
    Serial.println("Open http://192.168.4.1/wifi");
  }
}

void startNetworks() {
  pinMode(D9, INPUT_PULLUP);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  if (!adminPassword.length()) {
    return;
  }
  setupSsid = "AstroAtmos-Setup-" + String(static_cast<uint32_t>(ESP.getEfuseMac()), HEX);
  savedNetwork = settings.getString("wifi-good", "");
  if (validNetwork(savedNetwork)) {
    connectNetwork(savedNetwork);
  } else {
    openSetupNetwork();
  }
}

bool isSetupClient() {
  return provisioningAp && statusServer.client().localIP() == WiFi.softAPIP();
}

void closeSetupNetwork() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  provisioningAp = false;
}

void serviceNetworks() {
  uint32_t now = millis();
  if (!pendingNetwork && !tryingNetwork) {
    if (WiFi.status() == WL_CONNECTED) {
      wifiOfflineAt = 0;
      recoveryOffered = false;
    } else if (validNetwork(savedNetwork)) {
      if (wifiOfflineAt == 0) {
        wifiOfflineAt = now;
      }
      if (!recoveryOffered && now - wifiOfflineAt >= wifiRecoveryDelayMs) {
        recoveryOffered = true;
        openSetupNetwork();
      }
    }
    if (provisioningAp && now - setupOpenedAt >= setupWindowMs) {
      closeSetupNetwork();
    }
    // Do not rely on the core's reconnect chain alone. See LinkRecovery.h.
    if (validNetwork(savedNetwork)) {
      const bool hold = restartPending || uploadStarted ||
                        (provisioningAp && WiFi.softAPgetStationNum() > 0);
      const LinkAction action = linkRecoveryStep(
          linkRecovery, now, WiFi.isConnected(),
          WiFi.localIP() != IPAddress(0, 0, 0, 0), hold);
      if (action == LinkAction::Rejoin) {
        Serial.printf("Wi-Fi offline for %lu s. Rejoin attempt %lu.\n",
                      static_cast<unsigned long>((now - linkRecovery.offlineSinceMs) / 1000),
                      static_cast<unsigned long>(linkRecovery.rejoins));
        connectNetwork(savedNetwork);
      } else if (action == LinkAction::Restart) {
        Serial.println("Wi-Fi offline for 15 minutes. Restarting.");
        restartAt = now;
        restartPending = true;
      }
    }
  }

  if (digitalRead(D9) == LOW) {
    if (!bootHeldAt) {
      bootHeldAt = now;
    }
    if (!bootHandled && now - bootHeldAt >= 3000) {
      bootHandled = true;
      openSetupNetwork();
    }
  } else {
    bootHeldAt = 0;
    bootHandled = false;
  }

  if (pendingNetwork && now - networkTimer >= 750) {
    pendingNetwork = false;
    tryingNetwork = true;
    networkTimer = now;
    WiFi.setAutoReconnect(false);
    connectNetwork(candidateNetwork);
    return;
  }
  if (!tryingNetwork) {
    return;
  }
  bool joined = now - networkTimer >= 1000 && WiFi.status() == WL_CONNECTED &&
      WiFi.localIP() != IPAddress(0, 0, 0, 0) &&
      WiFi.SSID() == candidateNetwork.substring(0, candidateNetwork.indexOf('\n'));
  if (!joined && now - networkTimer < 25000) {
    return;
  }
  tryingNetwork = false;
  WiFi.setAutoReconnect(true);
  bool ownerSaved = candidateAdminPassword.isEmpty();
  if (joined && !ownerSaved) {
    ownerSaved = settings.putString("admin", candidateAdminPassword) == candidateAdminPassword.length();
    if (ownerSaved) {
      adminPassword = candidateAdminPassword;
    }
  }
  if (joined && ownerSaved &&
      settings.putString("wifi-good", candidateNetwork) == candidateNetwork.length()) {
    savedNetwork = candidateNetwork;
    if (provisioningAp) {
      closeSetupNetwork();
    }
    wifiNotice = "New Wi-Fi saved.";
    Serial.print("AstroAtmos address: http://");
    Serial.println(WiFi.localIP());
  } else {
    wifiNotice = "Wi-Fi change failed. Previous settings were kept.";
    Serial.println(wifiNotice);
    if (validNetwork(savedNetwork)) {
      connectNetwork(savedNetwork);
    } else {
      WiFi.disconnect(false, false);
      openSetupNetwork();
    }
  }
  candidateNetwork = "";
  candidateAdminPassword = "";
}

bool wifiPageAuthorized() {
  const bool firstSetup = isSetupClient() && !validNetwork(savedNetwork);
  const char* password = firstSetup ? setupDefault : adminPassword.c_str();
  const char* realm = firstSetup ? "AstroAtmos Setup" : "AstroAtmos";
  if (*password && statusServer.authenticate("admin", password)) {
    return true;
  }
  statusServer.requestAuthentication(DIGEST_AUTH, realm);
  return false;
}

void registerWifiPage() {
  if (!adminPassword.length()) {
    return;
  }
  statusServer.on("/wifi", HTTP_GET, []() {
    if (!wifiPageAuthorized()) {
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");
    String page = F("<!doctype html><meta name='viewport' content='width=device-width'>"
                    "<title>AstroAtmos Wi-Fi</title><body style='font:1rem system-ui;margin:2rem'>"
                    "<h1>Wi-Fi setup</h1><p><a href='/'>Dashboard</a></p><p>");
    page += wifiNotice;
    page += F("</p><form method='post' action='/wifi'>"
              "<p><label>Network name <input name='ssid' maxlength='32' required></label></p>"
              "<p><label>Wi-Fi password <input name='password' type='password' maxlength='63'></label></p>");
    if (!validNetwork(savedNetwork)) {
      page += F("<p><label>Choose an AstroAtmos admin password "
                "<input name='owner' type='password' minlength='12' maxlength='63' required>"
                "</label></p>");
    }
    page += F("<input type='hidden' name='token' value='");
    page += formToken;
    page += F("'><button>Connect and save</button></form></body>");
    statusServer.send(200, "text/html", page);
  });
  statusServer.on("/wifi", HTTP_POST, []() {
    if (!wifiPageAuthorized()) {
      return;
    }
    if (statusServer.arg("token") != formToken) {
      statusServer.send(403, "text/plain", "Reload Wi-Fi settings and try again.\n");
      return;
    }
    if (pendingNetwork || tryingNetwork || restartPending) {
      statusServer.send(409, "text/plain", "A change is already in progress.\n");
      return;
    }
    String ssid = statusServer.arg("ssid");
    String password = statusServer.arg("password");
    String record = ssid + "\n" + password;
    if (ssid.indexOf('\n') >= 0 || password.indexOf('\n') >= 0 || !validNetwork(record)) {
      statusServer.send(400, "text/plain", "Check the network name and password lengths.\n");
      return;
    }
    if (!validNetwork(savedNetwork)) {
      const String owner = statusServer.arg("owner");
      if (owner.length() < 12 || owner.length() > 63) {
        statusServer.send(400, "text/plain", "Choose an admin password of 12 to 63 characters.\n");
        return;
      }
      candidateAdminPassword = owner;
    }
    candidateNetwork = record;
    networkTimer = millis();
    pendingNetwork = true;
    wifiNotice = "Trying the new network.";
    statusServer.send(202, "text/plain",
        "Trying the new Wi-Fi. Find the new address in your router or Serial Monitor. If it fails, rejoin the previous network or setup hotspot and retry.\n");
  });
}


// Timing diagnostics does not set the XIAO or mount clock.
WiFiUDP timingUdp;
IPAddress timingServer;
bool timingActive;
bool timingPending;
uint32_t timingRequestAt;
uint32_t timingGoodAt;
int64_t timingSentUs;
int64_t timingUtcOffsetUs;
uint32_t timingRttUs;
uint8_t timingNonce[8];
uint32_t timingMatches;
uint32_t timingMismatches;
uint32_t timingSkipped;
uint32_t timingProbes;
uint32_t timingLastEdge;
constexpr unsigned int timingHistorySize = 12;
String timingMismatchLog[timingHistorySize];
uint32_t timingMismatchHead = 0;
int64_t sentenceStartUs = 0;
int sentenceStartBacklog = 0;
int sentenceEndBacklog = 0;
String timingLastResult = "Start a timing run from Settings.";

constexpr uint32_t mountClockPollMs = 3000;

constexpr unsigned clockEvidenceNeeded = 5;
uint32_t lastMountClockPoll;
uint32_t mountClockSamples;
uint32_t lastClockSampleAt;
char lastClockSampleSource;
unsigned clockEvidenceCount;
int clockEvidenceSign;
int64_t lastMountClockOffsetUs;
int64_t lastMountClockUncertaintyUs;
uint32_t lastMountClockRttUs;
String mountClockReport = "Start the timing diagnostic with a mount target configured.";

int64_t gpsClockEpochUs;
PpsStamp gpsClockAnchor{};
uint32_t lastClockWriteAt;
bool clockVerificationPending;
bool clockWriteHeld;
int64_t offsetBeforeClockWrite;
int64_t uncertaintyBeforeClockWrite;
int64_t appliedClockStepUs;
char clockWriteSource;
String lastClockWrite = "No clock correction sent.";
bool clockReferenceStartedForPolicy = false;
uint32_t clockReferenceRevision;
char clockEvidenceSource;
bool siteMountParked(WiFiClient& client);

uint32_t readNtpWord(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) |
         (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | data[3];
}

void serviceTimingReference(bool connected) {
  if (!timingActive || !connected) {
    return;
  }
  const uint32_t now = millis();
  if (timingPending && timingUdp.parsePacket() > 0) {
    const int64_t receivedUs = esp_timer_get_time();
    uint8_t reply[48];
    const int size = timingUdp.read(reply, sizeof(reply));
    if (size == sizeof(reply) && timingUdp.remoteIP() == timingServer &&
        timingUdp.remotePort() == 123 && (reply[0] & 7) == 4 &&
        (reply[0] >> 6) != 3 && reply[1] >= 1 && reply[1] <= 15 &&
        memcmp(reply + 24, timingNonce, sizeof(timingNonce)) == 0) {
      timingPending = false;
      const int64_t rtt = receivedUs - timingSentUs;
      const uint32_t ntpSeconds = readNtpWord(reply + 40);
      if (rtt >= 0 && rtt <= 150000 && ntpSeconds >= 2208988800UL) {
        const int64_t seconds = static_cast<int64_t>(ntpSeconds) - 2208988800LL;
        const uint64_t fractionUs =
            (static_cast<uint64_t>(readNtpWord(reply + 44)) * 1000000ULL) >> 32;
        timingUtcOffsetUs = seconds * 1000000LL + static_cast<int64_t>(fractionUs)
                            - (timingSentUs + rtt / 2);
        timingRttUs = static_cast<uint32_t>(rtt);
        timingGoodAt = now;
        ++timingProbes;
      }
    }
  }
  if (timingPending && now - timingRequestAt > 1500) {
    timingPending = false;
  }
  if (timingPending || (timingRequestAt && now - timingRequestAt < 8000)) {
    return;
  }

  timingRequestAt = now;
  uint8_t request[48] = {};
  request[0] = 0x23;  // NTP v4 client request.
  for (auto& byte : timingNonce) {
    byte = static_cast<uint8_t>(esp_random());
  }
  memcpy(request + 40, timingNonce, sizeof(timingNonce));
  if (timingUdp.beginPacket(timingServer, 123)) {
    timingUdp.write(request, sizeof(request));
    timingSentUs = esp_timer_get_time();
    timingPending = timingUdp.endPacket() == 1;
  }
}

constexpr unsigned timingQueueSize = 4;
constexpr int64_t timingPairWaitUs = 1300000;
struct TimingLabel {
  int seconds;
  char text[16];
  int64_t receivedUs;
  int64_t startUs;
  int startBacklog;
  int endBacklog;
};
TimingLabel timingQueue[timingQueueSize];
unsigned timingQueueHead;
unsigned timingQueueCount;
uint32_t timingHistoricalMatches;
uint32_t timingDeferredMatches;
uint32_t timingDuplicateLabels;

void checkRmcTiming(TinyGPSCustom& clockField, TinyGPSCustom& validityField) {
  const char* label = clockField.value();
  const char* validity = validityField.value();
  if (!timingActive || validity[0] != 'A') {
    return;
  }
  if (!timingProbes || millis() - timingGoodAt > 30000 || strlen(label) < 6) {
    ++timingSkipped;
    return;
  }
  for (int i = 0; i < 6; ++i) {
    if (label[i] < '0' || label[i] > '9') {
      ++timingSkipped;
      return;
    }
  }
  if (label[6] == '.') {
    for (const char* digit = label + 7; *digit; ++digit) {
      if (*digit != '0') {
        ++timingSkipped;
        return;
      }
    }
  } else if (label[6] != '\0') {
    ++timingSkipped;
    return;
  }
  const int hour = (label[0] - '0') * 10 + label[1] - '0';
  const int minute = (label[2] - '0') * 10 + label[3] - '0';
  const int second = (label[4] - '0') * 10 + label[5] - '0';
  if (hour > 23 || minute > 59 || second > 59 || timingQueueCount == timingQueueSize) {
    ++timingSkipped;
    return;
  }

  TimingLabel& entry = timingQueue[(timingQueueHead + timingQueueCount) % timingQueueSize];
  entry.seconds = hour * 3600 + minute * 60 + second;
  snprintf(entry.text, sizeof(entry.text), "%s", label);
  entry.receivedUs = esp_timer_get_time();
  entry.startUs = sentenceStartUs;
  entry.startBacklog = sentenceStartBacklog;
  entry.endBacklog = sentenceEndBacklog;
  ++timingQueueCount;
}

void serviceTimingPairs() {
  if (!timingQueueCount) {
    return;
  }

  PpsStamp edges[ppsHistorySize];
  uint32_t latestSequence;
  portENTER_CRITICAL(&ppsLock);
  latestSequence = ppsEdges;
  for (unsigned i = 0; i < ppsHistorySize; ++i) {
    edges[i] = ppsHistory[i];
  }
  portEXIT_CRITICAL(&ppsLock);

  const int64_t nowUs = esp_timer_get_time();
  while (timingQueueCount) {
    const TimingLabel& entry = timingQueue[timingQueueHead];
    PpsStamp selected{};
    int64_t phaseUs = 0;
    const bool referenceFresh = timingProbes && millis() - timingGoodAt <= 30000;
    const PpsMatchResult result = referenceFresh
        ? matchUtcLabel(edges, ppsHistorySize, entry.seconds, entry.receivedUs,
                        timingUtcOffsetUs, timingRttUs, selected, phaseUs)
        : PpsMatchResult::Waiting;
    if (referenceFresh && result == PpsMatchResult::Waiting &&
        nowUs - entry.receivedUs < timingPairWaitUs) {
      break;
    }
    timingQueueHead = (timingQueueHead + 1) % timingQueueSize;
    --timingQueueCount;

    if (!referenceFresh) {
      ++timingSkipped;
      continue;
    }
    if (result != PpsMatchResult::Matched) {
      ++timingMismatches;
      char detail[160];
      snprintf(detail, sizeof(detail),
               "RMC %s | %s | latest PPS #%lu | UART queued start/end %d/%d",
               entry.text, result == PpsMatchResult::Ambiguous ? "multiple edges" : "no matching edge",
               static_cast<unsigned long>(latestSequence), entry.startBacklog, entry.endBacklog);
      timingMismatchLog[timingMismatchHead++ % timingHistorySize] = detail;
      timingLastResult = detail;
      continue;
    }
    if (selected.sequence <= timingLastEdge) {
      ++timingDuplicateLabels;
      continue;
    }

    timingLastEdge = selected.sequence;
    gpsClockAnchor = selected;
    gpsClockEpochUs = ((selected.us + timingUtcOffsetUs + 500000) / 1000000) * 1000000;
    ++timingMatches;
    const int64_t lagUs = entry.receivedUs - selected.us;
    if (lagUs < 0) {
      ++timingDeferredMatches;
    } else if (lagUs >= 1000000) {
      ++timingHistoricalMatches;
    }
    char summary[200];
    snprintf(summary, sizeof(summary),
             "RMC UTC %02d:%02d:%02d | matched PPS #%lu | edge phase: %+.1f ms | RMC parsed %+.1f ms relative to edge",
             entry.seconds / 3600, entry.seconds / 60 % 60, entry.seconds % 60,
             static_cast<unsigned long>(selected.sequence), phaseUs / 1000.0, lagUs / 1000.0);
    timingLastResult = summary;
  }
}


bool parseMountJulianUtc(const String& reply, int64_t& epochUs) {
  // GJD2 gives seven whole and eight fractional Julian-date digits.
  // A leap-second suffix is deliberately excluded from this Unix-time comparison.
  if (reply.length() != 16 || reply[7] != '.') {
    return false;
  }
  uint32_t days = 0;
  uint32_t fraction = 0;
  for (unsigned i = 0; i < reply.length(); ++i) {
    if (i == 7) {
      continue;
    }
    const char digit = reply[i];
    if (digit < '0' || digit > '9') {
      return false;
    }
    if (i < 7) {
      days = days * 10 + digit - '0';
    } else {
      fraction = fraction * 10 + digit - '0';
    }
  }
  if (days < 2451544 || days >= 2488070) {  // Reject implausible clock dates.
    return false;
  }
  epochUs = (static_cast<int64_t>(days) - 2440587LL) * 86400000000LL
            + static_cast<int64_t>(fraction) * 864LL - 43200000000LL;
  return true;
}

void resetClockEvidence(const char* reason) {
  clockEvidenceCount = 0;
  clockEvidenceSign = 0;
  mountClockReport = reason;
}

void startClockReferenceWhenEnabled(bool networkReady) {
  if (!networkReady || operatingMode != '3' || clockPolicy != '1') {
    return;
  }
  if (clockReferenceStartedForPolicy && clockReferenceRevision == outputRevision) {
    return;
  }
  IPAddress server;
  if (!server.fromString(configuredNtp)) {
    return;
  }
  timingUdp.stop();
  timingServer = server;
  timingActive = timingUdp.begin(0) == 1;
  timingPending = false;
  timingRequestAt = 0;
  timingProbes = 0;
  gpsClockAnchor = {};
  clockReferenceStartedForPolicy = timingActive;
  clockReferenceRevision = outputRevision;
}

bool chooseClockReference(int64_t& offsetUs, int64_t& uncertaintyUs, char& source) {
  const uint32_t referenceAgeMs = millis() - timingGoodAt;
  if (clockSource != '1' && gpsClockAnchor.sequence &&
      gps.location.isValid() && gps.location.age() <= 3000) {
    uint32_t sequence;
    int64_t edgeUs = 0;
    portENTER_CRITICAL(&ppsLock);
    sequence = ppsEdges;
    if (sequence) {
      edgeUs = ppsHistory[(sequence - 1) % ppsHistorySize].us;
    }
    portEXIT_CRITICAL(&ppsLock);
    const int64_t ageUs = esp_timer_get_time() - edgeUs;
    const uint32_t elapsedPulses = sequence - gpsClockAnchor.sequence;
    const int64_t elapsedUs = static_cast<int64_t>(elapsedPulses) * 1000000;
    const int64_t cadenceErrorUs = edgeUs - gpsClockAnchor.us - elapsedUs;
    if (sequence && elapsedPulses <= 900 && ageUs >= 0 && ageUs <= 2200000 &&
        llabs(cadenceErrorUs) <= 2000 + elapsedUs / 5000) {
      offsetUs = gpsClockEpochUs + elapsedUs - edgeUs;
      uncertaintyUs = 2000 + ageUs / 10000;
      source = 'G';
      return true;
    }
  }
  if (clockSource != '2' && timingProbes && referenceAgeMs <= 30000) {
    offsetUs = timingUtcOffsetUs;
    uncertaintyUs = timingRttUs / 2 + (referenceAgeMs + 9) / 10;
    source = 'N';
    return true;
  }
  return false;
}

void maybeCorrectParkedClock(char source, int64_t measuredOffset, int64_t uncertainty) {
  if (operatingMode != '3' || clockPolicy != '1' ||
      clockEvidenceCount < clockEvidenceNeeded || clockVerificationPending || clockWriteHeld) {
    return;
  }
  if (llabs(measuredOffset) > 2000000) {
    lastClockWrite = "Clock write held: offset exceeds 2 seconds. Verify UTC on the controller.";
    return;
  }
  const uint32_t now = millis();
  if (lastClockWriteAt && now - lastClockWriteAt < 30000) {
    return;
  }
  WiFiClient client;
  if (!client.connect(mountHost.c_str(), mountPort, 500) ||
      !readEmulatorField(client, ":GVP#").equalsIgnoreCase("10micron GM1000HPS") ||
      !siteMountParked(client)) {
    lastClockWrite = "Clock correction deferred: parked GM1000HPS required.";
    return;
  }
  int64_t offset, referenceUncertainty;
  char currentSource;
  if (!chooseClockReference(offset, referenceUncertainty, currentSource) ||
      currentSource != source || uncertainty >= clockThresholdMs * 1000LL) {
    resetClockEvidence("Clock reference changed before correction.");
    return;
  }
  const int64_t safeUs = llabs(measuredOffset) - uncertainty;
  const long stepMs = safeUs > 250000 ? 250 : static_cast<long>(safeUs / 1000);
  // Independent before/after reads each contribute measurement uncertainty.
  if (stepMs * 1000LL <= 2 * uncertainty) {
    lastClockWrite = "Clock correction deferred: proposed step is too small to verify at current latency.";
    return;
  }
  char command[20];
  snprintf(command, sizeof(command), ":NUtim%c%03ld#",
           measuredOffset < 0 ? '-' : '+', stepMs);
  lastClockWriteAt = millis();
  const int ack = readSetterAck(client, command);
  lastClockWrite = String(command) + " " + describeSetterAck(ack);
  lastClockWrite += ". Waiting for independent clock readback.";
  clockVerificationPending = true;
  offsetBeforeClockWrite = measuredOffset;
  uncertaintyBeforeClockWrite = uncertainty;
  appliedClockStepUs = stepMs * 1000LL;
  clockWriteSource = source;
  resetClockEvidence("Clock write attempted. Gathering new offset samples.");
}


void serviceMountClockComparison(bool mountLinkReady) {
  static String previousHost;
  static uint16_t previousPort;
  static uint32_t previousRevision;
  if (previousHost != mountHost || previousPort != mountPort || previousRevision != outputRevision) {
    previousHost = mountHost;
    previousPort = mountPort;
    previousRevision = outputRevision;
    clockVerificationPending = false;
    clockWriteHeld = false;
    lastMountClockPoll = mountClockSamples = 0;
    resetClockEvidence("Mount target changed. Waiting for a fresh clock read.");
  }
  if (clockVerificationPending && millis() - lastClockWriteAt >= 30000) {
    clockVerificationPending = false;
    clockWriteHeld = true;
    lastClockWrite += " Readback could not verify a reduction. Corrections paused until settings are saved again.";
  }
  if (!timingActive || !mountLinkReady || operatingMode == '0') {
    resetClockEvidence("Mount clock comparison is inactive.");
    return;
  }
  const uint32_t now = millis();
  int64_t referenceOffsetUs, referenceUncertaintyUs;
  char activeSource;
  if (!chooseClockReference(referenceOffsetUs, referenceUncertaintyUs, activeSource)) {
    resetClockEvidence("Waiting for the selected time source to qualify.");
    return;
  }
  if (lastMountClockPoll && now - lastMountClockPoll < mountClockPollMs) {
    return;
  }
  lastMountClockPoll = now;

  WiFiClient client;
  if (!client.connect(mountHost.c_str(), mountPort, 500)) {
    resetClockEvidence("Mount clock read unavailable: TCP connect failed.");
    return;
  }

  const int64_t before = esp_timer_get_time();
  const String reply = readEmulatorField(client, ":GJD2#");
  const int64_t after = esp_timer_get_time();
  int64_t mountEpochUs;
  if (!parseMountJulianUtc(reply, mountEpochUs)) {
    resetClockEvidence("Mount UTC unavailable: expected a normal GJD2 reply.");
    return;
  }

  const int64_t thresholdUs = clockThresholdMs * 1000LL;
  lastMountClockRttUs = static_cast<uint32_t>(after - before);
  const int64_t midpoint = before + (after - before) / 2;
  lastMountClockOffsetUs = midpoint + referenceOffsetUs - mountEpochUs;
  lastMountClockUncertaintyUs = referenceUncertaintyUs + lastMountClockRttUs / 2 + 864;
  lastClockSampleAt = millis();
  lastClockSampleSource = activeSource;
  ++mountClockSamples;
  if (clockVerificationPending) {
    const int64_t improvementUs = llabs(offsetBeforeClockWrite) - llabs(lastMountClockOffsetUs);
    const int64_t combinedUncertainty = uncertaintyBeforeClockWrite + lastMountClockUncertaintyUs;
    if (activeSource == clockWriteSource && improvementUs > combinedUncertainty &&
        improvementUs >= appliedClockStepUs / 2) {
      clockVerificationPending = false;
      lastClockWrite += " Readback verified a reduction in offset.";
    }
    return;
  }

  if (lastMountClockUncertaintyUs >= thresholdUs) {
    resetClockEvidence("Selected threshold unsupported by current measurement uncertainty.");
    return;
  }
  const int sign = lastMountClockOffsetUs < 0 ? -1 : 1;
  if (llabs(lastMountClockOffsetUs) <= thresholdUs + lastMountClockUncertaintyUs) {
    resetClockEvidence("Offset is within the threshold or its uncertainty band.");
    return;
  }
  if (clockEvidenceSign != sign || clockEvidenceSource != activeSource) {
    clockEvidenceCount = 0;
    clockEvidenceSign = sign;
    clockEvidenceSource = activeSource;
  }
  if (clockEvidenceCount < clockEvidenceNeeded) {
    ++clockEvidenceCount;
  }
  mountClockReport = clockEvidenceCount >= clockEvidenceNeeded
      ? "Five consistent measurements support crossing the selected threshold."
      : "Gathering five consistent measurements beyond the threshold.";
  maybeCorrectParkedClock(activeSource, lastMountClockOffsetUs, lastMountClockUncertaintyUs);
}


void registerTimingPage() {
  statusServer.on("/timing", HTTP_GET, []() {
    statusServer.sendHeader("Cache-Control", "no-store");
    String page = F("<!doctype html><meta charset='utf-8'>"
                    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                    "<meta http-equiv='refresh' content='5'><title>AstroAtmos Timing</title>"
                    "<h1>GPS / PPS timing</h1><p><a href='/settings'>Settings</a></p><pre>");
    page += timingLastResult;
    uint32_t raw, accepted, widthRejects, spacingRejects, pulseWidth;
    portENTER_CRITICAL(&ppsLock);
    raw = ppsRawRises;
    accepted = ppsEdges;
    widthRejects = ppsBadWidth;
    spacingRejects = ppsTooClose;
    pulseWidth = ppsLastWidthUs;
    portEXIT_CRITICAL(&ppsLock);
    page += "\n\nPPS input counters (since boot):";
    page += "\nRaw rising edges: " + String(raw);
    page += "\nQualified pulses: " + String(accepted);
    page += "\nRejected pulse width: " + String(widthRejects);
    page += "\nRejected close spacing: " + String(spacingRejects);
    page += "\nLast qualified pulse width: " + String(pulseWidth / 1000.0, 1) + " ms";
    page += "\nMatched labels: " + String(timingMatches);
    page += "\nMismatched labels: " + String(timingMismatches);
    page += "\nSkipped samples: " + String(timingSkipped);
    page += "\nMatched to an earlier edge: " + String(timingHistoricalMatches);
    page += "\nMatched after waiting for edge: " + String(timingDeferredMatches);
    page += "\nDuplicate or out-of-order labels ignored: " + String(timingDuplicateLabels);
    page += "\nAccepted NTP probes: " + String(timingProbes);
    if (timingProbes) {
      page += "\nReference age: " + String((millis() - timingGoodAt) / 1000) + " s";
      page += "\nNTP round trip: " + String(timingRttUs / 1000.0, 1) + " ms";
    }
    page += "\n\nMount clock comparison:\n" + mountClockReport;
    int64_t activeOffset, activeUncertainty;
    char activeSource;
    if (chooseClockReference(activeOffset, activeUncertainty, activeSource)) {
      page += activeSource == 'G' ? "\nActive source: GPS/PPS" : "\nActive source: NTP";
    }
    page += "\nCorrection threshold: " + String(clockThresholdMs) + " ms";
    page += "\nLast clock action: " + lastClockWrite;
    page += "\nMount clock samples: " + String(mountClockSamples);
    page += "\nConsistent samples beyond threshold: " + String(clockEvidenceCount) + " / 5";
    if (mountClockSamples) {
      page += "\nLast offset (reference minus mount): " +
              String(lastMountClockOffsetUs / 1000.0, 3) + " ms";
      page += "\nLast estimated uncertainty: +/-" +
              String(lastMountClockUncertaintyUs / 1000.0, 3) + " ms";
      page += "\nLast mount query round trip: " +
              String(lastMountClockRttUs / 1000.0, 3) + " ms";
    }
    page += "\n\nRecent mismatches (oldest first):\n";
    if (timingMismatchHead) {
      const uint32_t first = timingMismatchHead > timingHistorySize
          ? timingMismatchHead - timingHistorySize : 0;
      for (uint32_t i = first; i < timingMismatchHead; ++i) {
        page += timingMismatchLog[i % timingHistorySize];
        page += "\n";
      }
    } else {
      page += "None recorded.\n";
    }
    page += F("</pre>");
    statusServer.send(200, "text/html", page);
  });

  statusServer.on("/timing/start", HTTP_POST, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Join home Wi-Fi to run diagnostics.\n");
      return;
    }
    if (!statusServer.authenticate("admin", adminPassword.c_str())) {
      statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
      return;
    }
    if (statusServer.arg("token") != formToken || !timingServer.fromString(statusServer.arg("ntp"))) {
      statusServer.send(400, "text/plain", "Refresh Settings and provide a numeric NTP server IPv4 address.\n");
      return;
    }
    timingUdp.stop();
    timingActive = timingUdp.begin(0) == 1;
    timingPending = false;
    timingRequestAt = 0;
    timingProbes = timingMatches = timingMismatches = timingSkipped = timingLastEdge = 0;
    timingMismatchHead = 0;
    lastMountClockPoll = mountClockSamples = 0;
    resetClockEvidence("Waiting for the first mount clock read.");
    timingQueueHead = timingQueueCount = 0;
    gpsClockAnchor = {};
    timingHistoricalMatches = timingDeferredMatches = timingDuplicateLabels = 0;
    timingLastResult = timingActive ? "Waiting for an NTP response and valid GPS/PPS."
                                   : "Could not open the NTP UDP socket.";
    statusServer.sendHeader("Location", "/timing");
    statusServer.send(303, "text/plain", "Timing diagnostic started.\n");
  });
}


constexpr uint32_t siteWindowMs = 120000;
constexpr uint32_t siteFreshMs = 3500;
uint32_t siteStartedAt;
uint32_t siteLastAt;
uint32_t siteCount;
uint32_t siteResetCount;
const char* siteLastReset = "No qualifying samples received yet";
double siteAnchorLat;
double siteAnchorLon;
double siteLat;
double siteLon;
double siteElevation;

double siteAngleDifference(double a, double b) {
  return remainder(a - b, 360.0);
}

void collectSiteFix() {
  if (!gps.altitude.isUpdated()) {
    return;
  }
  const double meters = gps.altitude.meters();
  const uint32_t now = millis();
  const bool threeD = (gpFixType.isValid() && gpFixType.age() < siteFreshMs &&
                      strcmp(gpFixType.value(), "3") == 0) ||
                     (gnFixType.isValid() && gnFixType.age() < siteFreshMs &&
                      strcmp(gnFixType.value(), "3") == 0);
  const char* rejected = nullptr;
  if (!threeD) {
    rejected = "No recent 3D fix report";
  } else if (!gps.location.isValid() || gps.location.age() > 1500) {
    rejected = "Position missing or stale";
  } else if (!gps.hdop.isValid() || gps.hdop.age() > 1500) {
    rejected = "HDOP missing or stale";
  } else if (gps.hdop.hdop() > 2.5) {
    rejected = "HDOP above 2.5";
  } else if (!gps.satellites.isValid() || gps.satellites.value() < 5) {
    rejected = "Fewer than five satellites";
  } else if (!isfinite(meters) || meters < -1000 || meters > 9999.9) {
    rejected = "Elevation outside the supported range";
  }
  if (rejected) {
    if (siteCount) {
      ++siteResetCount;
    }
    siteLastReset = rejected;
    siteCount = 0;
    return;
  }
  const double lat = gps.location.lat();
  const double lon = gps.location.lng();
  if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90 || fabs(lon) > 180) {
    siteCount = 0;
    return;
  }
  const double latError = lat - siteAnchorLat;
  const double lonError = siteAngleDifference(lon, siteAnchorLon) *
                          cos(lat * 0.017453292519943295);
  const bool moved = hypot(latError, lonError) * 111195.0 > 25.0;
  if (siteCount && (now - siteLastAt > siteFreshMs || moved)) {
    ++siteResetCount;
    siteLastReset = moved ? "GPS position moved more than 25 m from the window start"
                          : "Gap between valid samples exceeded 3.5 s";
    siteCount = 0;
  }
  if (!siteCount) {
    siteStartedAt = now;
    siteAnchorLat = siteLat = lat;
    siteAnchorLon = siteLon = lon;
    siteElevation = meters;
    siteCount = 1;
  } else {
    if (siteCount < 120) {
      ++siteCount;
    }
    siteLat += (lat - siteLat) / siteCount;
    siteLon = remainder(siteLon + siteAngleDifference(lon, siteLon) / siteCount, 360.0);
    siteElevation += (meters - siteElevation) / siteCount;
  }
  siteLastAt = now;
}

bool stableSiteFix() {
  const uint32_t now = millis();
  return siteCount >= 60 && now - siteStartedAt >= siteWindowMs &&
         now - siteLastAt <= siteFreshMs;
}

bool parseSiteAngle(const String& reply, bool longitude, SiteAngle& angle) {
  const char* raw = reply.c_str();
  const unsigned width = longitude ? 3 : 2;
  const double limit = longitude ? 180 : 90;
  if (reply.length() < width + 4 || (*raw != '+' && *raw != '-')) {
    return false;
  }
  unsigned degrees = 0;
  for (unsigned i = 1; i <= width; ++i) {
    if (raw[i] < '0' || raw[i] > '9') {
      return false;
    }
    degrees = degrees * 10 + raw[i] - '0';
  }
  const char* next = raw + width + 1;
  if (*next != '*' && *next != ':' && static_cast<unsigned char>(*next) != 0xdf) {
    return false;
  }
  ++next;
  if (next[0] < '0' || next[0] > '9' || next[1] < '0' || next[1] > '9') {
    return false;
  }
  const unsigned minutes = (next[0] - '0') * 10 + next[1] - '0';
  if (minutes >= 60) {
    return false;
  }
  next += 2;
  unsigned seconds = 0;
  unsigned tenth = 0;
  unsigned resolution = 600;
  if (*next == ':') {
    ++next;
    if (next[0] < '0' || next[0] > '9' || next[1] < '0' || next[1] > '9') {
      return false;
    }
    seconds = (next[0] - '0') * 10 + next[1] - '0';
    if (seconds >= 60) {
      return false;
    }
    next += 2;
    resolution = 10;
    if (*next == '.') {
      ++next;
      if (*next < '0' || *next > '9') {
        return false;
      }
      tenth = *next++ - '0';
      resolution = 1;
    }
  }
  const double magnitude = degrees + (minutes * 600 + seconds * 10 + tenth) / 36000.0;
  if (*next != '\0' || magnitude > limit) {
    return false;
  }
  angle.degrees = *raw == '-' ? -magnitude : magnitude;
  angle.resolutionTenths = resolution;
  return true;
}

void encodeSiteAngle(char* buffer, size_t size, bool longitude,
                     double degrees, unsigned stepTenths, double& expected) {
  const long units = lround(fabs(degrees) * 36000.0 / stepTenths) * stepTenths;
  expected = (degrees < 0 ? -units : units) / 36000.0;
  const char* command = longitude ? "Sg" : "St";
  const char sign = degrees < 0 ? '-' : '+';
  const int width = longitude ? 3 : 2;
  const long dd = units / 36000;
  const long mm = units / 600 % 60;
  const long ss = units / 10 % 60;
  if (stepTenths == 600) {
    snprintf(buffer, size, ":%s%c%0*ld*%02ld#", command, sign, width, dd, mm);
  } else if (stepTenths == 10) {
    snprintf(buffer, size, ":%s%c%0*ld*%02ld:%02ld#", command, sign, width, dd, mm, ss);
  } else {
    snprintf(buffer, size, ":%s%c%0*ld*%02ld:%02ld.%ld#",
             command, sign, width, dd, mm, ss, units % 10);
  }
}

bool parseSiteElevation(const String& reply, double& elevation) {
  const char* begin = reply.c_str();
  char* end = nullptr;
  const double value = strtod(begin, &end);
  if (begin == end || *end || !isfinite(value) || value < -1000 || value > 9999.9) {
    return false;
  }
  elevation = value;
  return true;
}

bool siteMountParked(WiFiClient& client) {
  const String info = readEmulatorField(client, ":Ginfo#");
  int status = -1;
  int slewing = -1;
  return sscanf(info.c_str(), "%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%*[^,],%d,%d",
                &status, &slewing) == 2 && status == 5 && slewing == 0;
}

bool connectSiteMount(WiFiClient& client) {
  return WiFi.status() == WL_CONNECTED && !provisioningAp && !tryingNetwork &&
         !pendingNetwork && !restartPending &&
         client.connect(mountHost.c_str(), mountPort, 500) &&
         readEmulatorField(client, ":GVP#").equalsIgnoreCase("10micron GM1000HPS") &&
         client.print(":U2#") == 4;
}

bool applySiteAngle(WiFiClient& client, bool longitude, double input,
                    unsigned resolution, String& report) {
  report += longitude ? "Longitude: " : "Latitude: ";
  if (!stableSiteFix() || !siteMountParked(client)) {
    report += "blocked; mount must stay parked and GPS fix must stay fresh.\n";
    return false;
  }
  char command[32];
  double expected = 0;
  encodeSiteAngle(command, sizeof(command), longitude, input, resolution, expected);
  const bool acknowledged = sendWeatherTestWrite(client, command);
  SiteAngle readback{};
  const String reply = readEmulatorField(client, longitude ? ":Gg#" : ":Gt#");
  const double tolerance = resolution / 72000.0 + 0.0000001;
  const bool verified = parseSiteAngle(reply, longitude, readback) &&
                        readback.resolutionTenths <= resolution &&
                        fabs(siteAngleDifference(readback.degrees, expected)) <= tolerance;
  if (acknowledged && verified) {
    report += "verified at ";
    report += String(longitude ? -readback.degrees : readback.degrees, 7);
    report += " degrees.\n";
    return true;
  }
  report += "not verified; recheck the mount before retrying.\n";
  return false;
}

bool authorizeSitePage() {
  if (isSetupClient()) {
    statusServer.send(403, "text/plain", "Join home Wi-Fi for site setup.\n");
    return false;
  }
  if (!statusServer.authenticate("admin", adminPassword.c_str())) {
    statusServer.requestAuthentication(DIGEST_AUTH, "AstroAtmos");
    return false;
  }
  return true;
}

void registerSitePage() {
  statusServer.on("/site", HTTP_GET, []() {
    if (!authorizeSitePage()) {
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");
    String page = F("<!doctype html><meta name='viewport' content='width=device-width'>"
                    "<title>AstroAtmos Site</title>"
                    "<body style='font:1rem system-ui;margin:2rem;max-width:42rem'>"
                    "<h1>Site setup</h1><p><a href='/settings'>Settings</a> | "
                    "<a href='/'>Dashboard</a></p>");
    page += stableSiteFix() ? "<p>Stable 3D GPS fix is ready.</p>"
                            : "<p>Waiting for two minutes of stable 3D GPS fixes. Refresh to check.</p>";
    page += "<p>Stable window: " + String(siteCount ? (millis() - siteStartedAt) / 1000 : 0) +
            " s / 120 s | qualifying samples: " + String(siteCount) +
            " (need at least 60) | window resets: " + String(siteResetCount) + "</p>";
    page += "<p>Last reset or blocker: " + String(siteLastReset) + "</p>";
    if (siteCount && millis() - siteLastAt <= siteFreshMs) {
      page += "<p>GPS latitude: " + String(siteLat, 7) +
              " | GPS longitude: " + String(siteLon, 7) +
              " | GPS elevation: " + String(siteElevation, 1) + " m MSL</p>";
    }
    bool previewValid = false;
    if (operatingMode != '0') {
      WiFiClient client;
      if (connectSiteMount(client)) {
        SiteAngle lat{}, lon{};
        double elevation;
        const bool latOk = parseSiteAngle(readEmulatorField(client, ":Gt#"), false, lat);
        const bool lonOk = parseSiteAngle(readEmulatorField(client, ":Gg#"), true, lon);
        const bool elevationOk = parseSiteElevation(readEmulatorField(client, ":Gev#"), elevation);
        if (latOk && lonOk && elevationOk) {
          page += "<p>Mount latitude: " + String(lat.degrees, 7) +
                  " | Mount longitude: " + String(-lon.degrees, 7) +
                  " | Mount elevation: " + String(elevation, 1) + " m</p>";
          previewValid = lat.resolutionTenths == siteUltraPrecisionTenths &&
                         lon.resolutionTenths == siteUltraPrecisionTenths;
          if (!previewValid) {
            page += "<p>Mount reply is coarse. Commissioning requires ultra-precision readback.</p>";
          }
        }
      }
    }
    if (operatingMode == '4' && stableSiteFix() && previewValid) {
      page += F("<form method='post' action='/site'>"
                "<label><input type='checkbox' name='gpsElevation' value='1'> Also use GPS elevation</label>"
                "<p><label><input type='checkbox' name='confirm' value='1' required> "
                "I reviewed the site above and the mount is parked</label></p>"
                "<input type='hidden' name='token' value='");
      page += formToken;
      page += F("'><button>Apply GPS site once</button></form>");
    } else {
      page += F("<p>To apply, select Site commissioning in Settings, wait for GPS, "
                "and confirm the current mount site can be read.</p>");
    }
    statusServer.send(200, "text/html", page);
  });

  statusServer.on("/site", HTTP_POST, []() {
    if (!authorizeSitePage()) {
      return;
    }
    if (operatingMode != '4' || statusServer.arg("token") != formToken ||
        statusServer.arg("confirm") != "1" || !stableSiteFix()) {
      statusServer.send(409, "text/plain",
          "Site write blocked. Select Site commissioning, refresh the preview, and confirm a stable GPS fix.\n");
      return;
    }
    WiFiClient client;
    if (!connectSiteMount(client) || !siteMountParked(client)) {
      statusServer.send(409, "text/plain", "Site write blocked: expected a parked GM1000HPS.\n");
      return;
    }
    SiteAngle oldLat{}, oldLon{};
    double oldElevation;
    const bool latOk = parseSiteAngle(readEmulatorField(client, ":Gt#"), false, oldLat);
    const bool lonOk = parseSiteAngle(readEmulatorField(client, ":Gg#"), true, oldLon);
    const bool altitudeOk = parseSiteElevation(readEmulatorField(client, ":Gev#"), oldElevation);
    if (!latOk || !lonOk || !altitudeOk ||
        oldLat.resolutionTenths != siteUltraPrecisionTenths ||
        oldLon.resolutionTenths != siteUltraPrecisionTenths) {
      statusServer.send(409, "text/plain",
          "Site write blocked: current site requires ultra-precision coordinate readback and valid elevation.\n");
      return;
    }

    // Snapshot the proposal so all setters use one fix window.
    const double lat = siteLat;
    const double westLon = -siteLon;
    const double elevation = siteElevation;
    const bool useGpsElevation = statusServer.arg("gpsElevation") == "1";
    String report;
    healthSitePollAt = 0;
    healthSiteValid = false;
    bool ok = applySiteAngle(client, false, lat, siteUltraPrecisionTenths, report);
    if (ok) {
      ok = applySiteAngle(client, true, westLon, siteUltraPrecisionTenths, report);
    } else {
      report += "Longitude: skipped after latitude failure.\n";
    }
    if (ok && useGpsElevation && stableSiteFix() && siteMountParked(client)) {
      const long tenths = lround(elevation * 10.0);
      const long magnitude = labs(tenths);
      char command[24];
      snprintf(command, sizeof(command), ":Sev%c%04ld.%ld#",
               tenths < 0 ? '-' : '+', magnitude / 10, magnitude % 10);
      const bool acknowledged = sendWeatherTestWrite(client, command);
      double readback;
      ok = acknowledged && parseSiteElevation(readEmulatorField(client, ":Gev#"), readback) &&
           fabs(readback - tenths / 10.0) < 0.01;
      report += ok ? "Elevation: verified.\n" : "Elevation: not verified; recheck the mount.\n";
    } else if (useGpsElevation) {
      ok = false;
      report += "Elevation: skipped because a prior check or write failed.\n";
    } else {
      report += "Elevation: left at the existing setting.\n";
    }

    // Invalidate the confirmation form to prevent replaying this POST.
    formToken = randomToken();
    report += ok ? "PASS. Switch back to read-only or weather push when ready.\n"
                 : "Site was not fully verified. Review the mount site before retrying.\n";
    statusServer.send(ok ? 200 : 502, "text/plain", report);
  });
}


bool healthStartup = true;
bool healthAirOk;
bool healthPressureOk;

void appendSystemHealth(String& page) {
  const uint32_t now = millis();
  const bool mountEnabled = operatingMode != '0';
  const bool mountFresh = lastMountPollOk && now - lastMountSuccess < 25000;
  const bool weatherFresh = weatherSampleValid && now - weatherSampleAt < maxWeatherSampleAgeMs;
  const bool gpsReady = stableSiteFix();
  int64_t referenceOffset, referenceUncertainty;
  char referenceSource = 0;
  const bool referenceReady = timingActive &&
      chooseClockReference(referenceOffset, referenceUncertainty, referenceSource);
  const bool clockEnabled = mountEnabled &&
      (timingActive || (operatingMode == '3' && clockPolicy == '1'));
  bool allGood = true;
  String rows;
  auto row = [&](const char* name, bool enabled, bool good, const String& detail) {
    if (enabled && !good) {
      allGood = false;
    }
    rows += "<li><strong>";
    rows += name;
    rows += "</strong> &middot; ";
    rows += !enabled ? "Off" : good ? "Good" : "Unverified";
    rows += " &middot; ";
    rows += detail;
    rows += "</li>";
  };

  row("Weather sensors", true, weatherFresh && healthAirOk && healthPressureOk,
      !healthAirOk ? (healthPressureOk ? "SHT45 unavailable" : "SHT45 and BMP581 unavailable")
                   : !healthPressureOk ? "BMP581 unavailable"
                   : weatherFresh ? "Temperature, humidity and station pressure fresh" : "Readings stale");
  row("Mount link", mountEnabled, mountFresh, mountFresh ? "Recent poll" : "No fresh mount reply");

  const unsigned fields = operatingMode == '3' ? weatherFields - '0' : operatingMode == '2' ? 3 : 0;
  const bool pollAfterWrite = now - lastMountSuccess <= now - lastAutoWeatherAttempt;
  const bool weatherMatches = (!pollAfterWrite ||
      ((!(fields & 1) || fabs(polledMountTemp - round(lastVerifiedAir * 10) / 10) < 0.06) &&
       (!(fields & 2) || fabs(polledMountPressure - round(lastVerifiedPressure * 10) / 10) < 0.06)));
  const bool weatherGood = mountFresh && weatherFresh && weatherVerified &&
      lastWeatherAttemptPassed && weatherMatches;
  row("Mount weather", fields != 0, weatherGood,
      !fields ? "Weather writes disabled" : !mountFresh || !weatherFresh ? "Waiting for fresh data" :
      !weatherVerified || !lastWeatherAttemptPassed ? "No successful recent write verification" :
      !weatherMatches ? "Mount values differ from last verified write" : "Write readback verified");

  const bool siteEnabled = mountEnabled && operatingMode != '2';
  row("GPS position", true, gpsReady, gpsReady ? "Stable 3D fix" : "Waiting for stable 3D fix");
  const bool siteFresh = healthSiteValid && healthSiteRevision == outputRevision &&
      now - healthSitePollAt < 90000;
  String siteDetail = !siteEnabled ? "Site comparison disabled" : !gpsReady ? "Waiting for stable GPS" :
      "No fresh mount site readback";
  bool siteMatches = false;
  if (siteEnabled && mountFresh && siteFresh && gpsReady) {
    const double metersPerDegree = 111195.0;
    const double lonScale = cos((siteLat + healthSiteLat.degrees) * PI / 360.0);
    const double north = (siteLat - healthSiteLat.degrees) * metersPerDegree;
    const double east = siteAngleDifference(siteLon, -healthSiteLon.degrees) * metersPerDegree * lonScale;
    const double rounding = hypot(healthSiteLat.resolutionTenths,
        healthSiteLon.resolutionTenths * lonScale) * metersPerDegree / 72000.0;
    const double distance = hypot(north, east);
    siteMatches = distance <= 25.0 + rounding;
    siteDetail = siteMatches
        ? (distance > 25.0 ? "Within mount coordinate precision" : "Within site tolerance")
        : "Outside site tolerance";
    siteDetail += String(" (") + String(distance, 0) + " m apart)";
    if (healthElevationValid) {
      siteDetail += " | GPS minus mount elevation " + String(siteElevation - healthSiteElevation, 1) + " m";
    }
  }
  row("Mount site", siteEnabled, siteMatches, siteDetail);

  int64_t latestPpsUs = 0;
  portENTER_CRITICAL(&ppsLock);
  if (ppsEdges) {
    latestPpsUs = ppsHistory[(ppsEdges - 1) % ppsHistorySize].us;
  }
  portEXIT_CRITICAL(&ppsLock);
  const int64_t ppsAgeUs = esp_timer_get_time() - latestPpsUs;
  const bool ppsFresh = latestPpsUs && ppsAgeUs >= 0 && ppsAgeUs < 2200000;
  row("GPS pulse", clockEnabled && clockSource != '1', ppsFresh,
      !clockEnabled || clockSource == '1' ? "GPS timing not selected" :
      ppsFresh ? "Recent qualified PPS edge" : "No recent qualified PPS edge");

  row("Time reference", clockEnabled, referenceReady,
      !clockEnabled ? "Clock comparison inactive" : !referenceReady ? "Waiting for qualified time" :
      referenceSource == 'G' ? "GPS/PPS qualified" : "NTP qualified");
  const bool clockFresh = mountFresh && referenceReady && mountClockSamples &&
      lastClockSampleSource == referenceSource && now - lastClockSampleAt < 10000;
  const int64_t threshold = clockThresholdMs * 1000LL;
  const int64_t absOffset = llabs(lastMountClockOffsetUs);
  const bool clockGood = clockFresh && !clockWriteHeld && !clockVerificationPending &&
      absOffset + lastMountClockUncertaintyUs <= threshold;
  String clockDetail = !clockEnabled ? "Clock comparison inactive" : clockWriteHeld ? "Correction held after failed verification" :
      clockVerificationPending ? "Waiting for correction readback" : !clockFresh ? "No fresh clock comparison" :
      clockGood ? "Within tolerance" : absOffset - lastMountClockUncertaintyUs > threshold ?
      "Outside tolerance" : "Inconclusive at selected tolerance";
  if (clockEnabled && clockFresh) {
    clockDetail += String(" | ") + String(lastMountClockOffsetUs / 1000.0, 1) +
        " +/- " + String(lastMountClockUncertaintyUs / 1000.0, 1) + " ms";
  }
  if (clockEnabled && clockPolicy == '1' && !clockGood && !clockWriteHeld &&
      !clockVerificationPending && clockFresh && absOffset - lastMountClockUncertaintyUs > threshold) {
    clockDetail += " | Automatic corrections require the mount to be parked";
  }
  const bool clockInconclusive = clockEnabled && clockFresh && !clockGood &&
      !clockWriteHeld && !clockVerificationPending &&
      absOffset - lastMountClockUncertaintyUs <= threshold;
  const bool otherChecksGood = allGood;
  row("Mount clock", clockEnabled, clockGood, clockDetail);

  const bool needsAttention = otherChecksGood && clockInconclusive;
  const char* color = allGood ? "#166534" : healthStartup || needsAttention ? "#854d0e" : "#991b1b";
  const char* label = allGood ? "Good" : healthStartup ? "Starting" : needsAttention ? "Check clock" : "Fault";
  page += "<section><h2>System health</h2><strong style='color:";
  page += color;
  page += "'>";
  page += label;
  page += "</strong><ul>";
  page += rows;
  page += "</ul><p><a href='/timing'>Timing diagnostics</a></p></section>";
}

void setup() {
  Serial.begin(115200);

  Wire.begin(D4, D5, 100000);               // Red SDA, orange SCL
  Serial1.setRxBufferSize(4096);           // Buffer GPS data during TCP polling
  Serial1.begin(9600, SERIAL_8N1, D7, D6); // Green RX, blue TX
  pinMode(D3, INPUT_PULLDOWN);                       // Purple PPS
  attachInterrupt(digitalPinToInterrupt(D3), onPps, CHANGE);

  airReady = airSensor.begin();
  pressureReady = pressureSensor.begin(0x47, &Wire);
  if (pressureReady) {
    pressureReady = pressureSensor.setPowerMode(BMP5XX_POWERMODE_NORMAL);
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
    Serial.printf("Wi-Fi disconnect reason: %u\n",
                  static_cast<unsigned>(info.wifi_sta_disconnected.reason));
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

  statusServer.on("/", HTTP_GET, []() {
    if (isSetupClient()) {
      statusServer.sendHeader("Location", "/wifi");
      statusServer.send(303, "text/plain", "Open Wi-Fi setup.\n");
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");

    String page = F(
      "<!doctype html><html><head>"
      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<meta http-equiv='refresh' content='5'>"
      "<title>AstroAtmos</title></head>"
      "<body style='font:1rem system-ui;margin:2rem'>"
      "<h1>AstroAtmos</h1>"
    );
    page += F("<p><a href='/settings'>Settings</a> | <a href='/wifi'>Wi-Fi</a> | <a href='/site'>Site setup</a> | <a href='/outputs'>Mount outputs</a></p>");
    appendSystemHealth(page);
    page += "<p>";
    page += latestReport;
    page += F("</p><pre style='white-space:pre-wrap'>");

    String mountText = mountPageText();
    if (operatingMode == '0') {
      mountText = "Mode: sensors only";
    } else if (operatingMode == '4') {
      mountText = "Mode: site commissioning (manual apply only)\n\n" + mountText;
    } else if (operatingMode == '1') {
      mountText = "Mode: mount read-only\n\n" + mountText;
    } else {
      mountText += operatingMode == '3' ? "\nPush weather to mount (60-s moving average)\n"
                                        : "\nEmulator weather updates (60-s moving average)\n";
      if (lastAutoWeatherAttempt != 0) {
        mountText += "Last attempt ";
        mountText += String((millis() - lastAutoWeatherAttempt) / 1000);
        mountText += " s ago\n";
      }
      if (weatherSampleValid) {
        mountText += "Filtered inputs: ";
        mountText += String(latestAirC, 2) + " C | ";
        mountText += String(latestPressureHpa, 2) + " hPa\n";
      }
      mountText += autoWeatherReport;
    }
    mountText.replace("&", "&amp;");
    mountText.replace("<", "&lt;");
    mountText.replace(">", "&gt;");
    page += mountText;

    page += F("</pre></body></html>");
    statusServer.send(200, "text/html", page);
  });

  statusServer.on("/mount", HTTP_GET, []() {
    if (isSetupClient()) {
      statusServer.send(403, "text/plain", "Mount status is unavailable on the setup network.\n");
      return;
    }
    statusServer.sendHeader("Cache-Control", "no-store");
    statusServer.send(200, "text/plain", mountPageText());
  });
  registerSettings();
  registerOutputsPage();
  registerWifiPage();
  registerTimingPage();
  registerSitePage();
  statusServer.begin();
  Serial.println("Starting Wi-Fi connection...");
  startNetworks();
}



void sampleWeather(uint32_t now, char* airReport, char* pressureReport) {
  sensors_event_t humidity{};
  sensors_event_t temperature{};
  const bool airOk = airReady && airSensor.getEvent(&humidity, &temperature);
  const bool pressureOk = pressureReady && pressureSensor.performReading();
  const bool temperatureOk = airOk && isfinite(temperature.temperature) &&
      temperature.temperature >= -60.0f && temperature.temperature <= 60.0f;
  healthAirOk = temperatureOk && isfinite(humidity.relative_humidity) &&
      humidity.relative_humidity >= 0.0f && humidity.relative_humidity <= 100.0f;
  healthPressureOk = pressureOk && isfinite(pressureSensor.pressure) &&
      pressureSensor.pressure >= 300.0f && pressureSensor.pressure <= 1100.0f;
  weatherSampleValid = temperatureOk && healthPressureOk;

  if (weatherSampleValid) {
    const double air = temperature.temperature;
    const double pressure = pressureSensor.pressure;
    if (!weatherWindowReady || now - weatherSampleAt >= maxWeatherSampleAgeMs) {
      for (unsigned i = 0; i < weatherWindowSize; ++i) {
        weatherAirWindow[i] = air;
        weatherPressureWindow[i] = pressure;
      }
      weatherAirSum = air * weatherWindowSize;
      weatherPressureSum = pressure * weatherWindowSize;
      weatherWindowCursor = 0;
      weatherWindowReady = true;
    } else {
      weatherAirSum += air - weatherAirWindow[weatherWindowCursor];
      weatherPressureSum += pressure - weatherPressureWindow[weatherWindowCursor];
      weatherAirWindow[weatherWindowCursor] = air;
      weatherPressureWindow[weatherWindowCursor] = pressure;
      weatherWindowCursor = (weatherWindowCursor + 1) % weatherWindowSize;
    }
    latestAirC = weatherAirSum / weatherWindowSize;
    latestPressureHpa = weatherPressureSum / weatherWindowSize;
    weatherSampleAt = now;
  } else {
    weatherWindowReady = false;
  }

  if (airOk) {
    snprintf(airReport, 48, "Air %.2f C | RH %.1f%%",
             temperature.temperature, humidity.relative_humidity);
  } else {
    snprintf(airReport, 48, "SHT45 ERROR");
  }
  if (pressureOk) {
    snprintf(pressureReport, 32, "Station %.2f hPa", pressureSensor.pressure);
  } else {
    snprintf(pressureReport, 32, "BMP581 ERROR");
  }
}

void serviceWeatherPush() {
  const unsigned fields = operatingMode == '3' ? weatherFields - '0' : 3;
  if (!fields) {
    autoWeatherReport = "Weather push disabled in Mount outputs.\n";
    return;
  }
  if (!weatherSampleValid) {
    autoWeatherReport = "Writes blocked: invalid sensor pair\n";
    return;
  }
  const bool airChanged = (fields & 1) &&
      fabs(latestAirC - lastVerifiedAir) > weatherTemperatureThreshold;
  const bool pressureChanged = (fields & 2) &&
      fabs(latestPressureHpa - lastVerifiedPressure) > weatherPressureThreshold;
  if (weatherVerified && !airChanged && !pressureChanged) {
    return;
  }
  const uint32_t now = millis();
  if (!lastWeatherAttemptPassed && lastAutoWeatherAttempt &&
      now - lastAutoWeatherAttempt < weatherFailureRetryMs) {
    return;
  }
  lastAutoWeatherAttempt = now;
  lastWeatherAttemptPassed = updateMountWeather(autoWeatherReport) == 200;
  if (lastWeatherAttemptPassed) {
    weatherVerified = true;
    lastVerifiedAir = latestAirC;
    lastVerifiedPressure = latestPressureHpa;
  }
  Serial.print("Automatic weather update: ");
  Serial.print(autoWeatherReport);
}

void loop() {
  while (Serial1.available()) {
    const int queuedBytes = Serial1.available();
    const char nextByte = static_cast<char>(Serial1.read());
    if (nextByte == '$') {
      sentenceStartUs = esp_timer_get_time();
      sentenceStartBacklog = queuedBytes;
    }
    if (gps.encode(nextByte)) {
      sentenceEndBacklog = Serial1.available();
      collectSiteFix();
      if (gpTime.isUpdated() && gpValidity.isUpdated()) {
        checkRmcTiming(gpTime, gpValidity);
      }
      if (gnTime.isUpdated() && gnValidity.isUpdated()) {
        checkRmcTiming(gnTime, gnValidity);
      }
    }
  }

  serviceNetworks();
  const bool wifiConnected = WiFi.status() == WL_CONNECTED;
  startClockReferenceWhenEnabled(wifiConnected && !provisioningAp && !tryingNetwork && !pendingNetwork);
  serviceTimingReference(wifiConnected && !provisioningAp);
  serviceTimingPairs();
  const bool mountLinkReady = wifiConnected && !provisioningAp &&
                              !tryingNetwork && !pendingNetwork;
  if (wifiConnected && !wifiWasConnected) {
    Serial.print("AstroAtmos address: http://");
    Serial.println(WiFi.localIP());
  }
  wifiWasConnected = wifiConnected;
  if (healthStartup && millis() >= 180000) {
    healthStartup = false;
  }
  statusServer.handleClient();
  if (restartPending) {
    if (millis() - restartAt >= 750) {
      ESP.restart();
    }
    return;
  }
  serviceMountClockComparison(mountLinkReady);
  if (mountLinkReady && operatingMode != '0' &&
      (lastMountAttempt == 0 || millis() - lastMountAttempt >= 10000)) {
    pollMount();
  }
  static uint32_t lastSensorSample = 0;
  static uint32_t lastReport = 0;
  static unsigned long lastMessages = 0;
  static uint32_t lastPpsEdges = 0;
  static uint32_t lastRawPpsEdges = 0;
  static char airReport[48] = "Waiting for SHT45";
  static char pressureReport[32] = "Waiting for BMP581";

  const uint32_t now = millis();
  if (!lastSensorSample || now - lastSensorSample >= weatherSampleIntervalMs) {
    lastSensorSample = now;
    sampleWeather(now, airReport, pressureReport);
    if (mountLinkReady && (operatingMode == '2' || operatingMode == '3')) {
      serviceWeatherPush();
    }
  }
  if (now - lastReport < 5000) {
    return;
  }
  lastReport = now;

  const unsigned long messages = gps.passedChecksum();
  uint32_t edges, rawEdges;
  portENTER_CRITICAL(&ppsLock);
  edges = ppsEdges;
  rawEdges = ppsRawRises;
  portEXIT_CRITICAL(&ppsLock);
  const bool freshFix = gps.location.isValid() && gps.location.age() < 3000;
  const char* gpsStatus = "NO DATA";

  if (messages != lastMessages) {
    gpsStatus = freshFix ? "FIX" : "NO FIX";
  }

  snprintf(latestReport, sizeof(latestReport),
           "%s | %s | GPS %s | NMEA +%lu | PPS +%lu (raw +%lu)",
           airReport, pressureReport, gpsStatus, messages - lastMessages,
           static_cast<unsigned long>(edges - lastPpsEdges),
           static_cast<unsigned long>(rawEdges - lastRawPpsEdges));

  Serial.println(latestReport);
  lastMessages = messages;
  lastPpsEdges = edges;
  lastRawPpsEdges = rawEdges;
}
