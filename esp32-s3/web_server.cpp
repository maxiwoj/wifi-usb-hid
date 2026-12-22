#include "web_server.h"
#include <WiFi.h>
#include <WebServer.h>
#include <FS.h>
#include <esp_random.h>
#include <Preferences.h>
#include "wifi_manager.h"
#include "display_manager.h"
#include "hid_handler.h"
#include "ducky_parser.h"
#include "littlefs_manager.h"
#include "utils.h"
#include "config.h"

#if ENABLE_HTTPS
#include <WebServerSecure.h>
#include "certs.h"
#endif

WebServer server(80);

#if ENABLE_HTTPS
WebServerSecure secureServer(443);
bool httpsEnabled = false;
#endif

// Macro to handle both HTTP and HTTPS server responses
#if ENABLE_HTTPS
#define GET_ACTIVE_SERVER() (httpsEnabled && secureServer.client() ? secureServer : server)
#define SERVER_SEND(code, type, content) \
  do { \
    if (httpsEnabled && secureServer.client()) { \
      secureServer.send(code, type, content); \
    } else { \
      server.send(code, type, content); \
    } \
  } while(0)

#define SERVER_HAS_ARG(argname) (httpsEnabled && secureServer.client() ? secureServer.hasArg(argname) : server.hasArg(argname))
#define SERVER_ARG(argname) (httpsEnabled && secureServer.client() ? secureServer.arg(argname) : server.arg(argname))
#define SERVER_STREAM_FILE(file, type) \
  do { \
    if (httpsEnabled && secureServer.client()) { \
      secureServer.streamFile(file, type); \
    } else { \
      server.streamFile(file, type); \
    } \
  } while(0)
#define SERVER_AUTHENTICATE(user, pass) (httpsEnabled && secureServer.client() ? secureServer.authenticate(user, pass) : server.authenticate(user, pass))
#define SERVER_REQUEST_AUTH() \
  do { \
    if (httpsEnabled && secureServer.client()) { \
      secureServer.requestAuthentication(); \
    } else { \
      server.requestAuthentication(); \
    } \
  } while(0)
#define SERVER_SEND_HEADER(name, value) \
  do { \
    if (httpsEnabled && secureServer.client()) { \
      secureServer.sendHeader(name, value); \
    } else { \
      server.sendHeader(name, value); \
    } \
  } while(0)
#else
#define SERVER_SEND(code, type, content) server.send(code, type, content)
#define SERVER_HAS_ARG(argname) server.hasArg(argname)
#define SERVER_ARG(argname) server.arg(argname)
#define SERVER_STREAM_FILE(file, type) server.streamFile(file, type)
#define SERVER_AUTHENTICATE(user, pass) server.authenticate(user, pass)
#define SERVER_REQUEST_AUTH() server.requestAuthentication()
#define SERVER_SEND_HEADER(name, value) server.sendHeader(name, value)
#endif

// Multi-session auth — up to MAX_SESSIONS concurrent sessions, persisted to Preferences
#define MAX_SESSIONS 5

struct SessionEntry {
  String token;  // 32 hex chars
  String name;   // human-readable device name from User-Agent
};

static SessionEntry sessions[MAX_SESSIONS];
static int sessionCount = 0;

static String generateToken() {
  String token = "";
  for (int i = 0; i < 16; i++) {
    uint8_t b = (uint8_t)(esp_random() & 0xFF);
    if (b < 0x10) token += "0";
    token += String(b, HEX);
  }
  return token;
}

static void saveTokensToStorage() {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  prefs.putInt("s_count", sessionCount);
  for (int i = 0; i < MAX_SESSIONS; i++) {
    String tokKey = "s" + String(i) + "_tok";
    String namKey = "s" + String(i) + "_nam";
    if (i < sessionCount) {
      prefs.putString(tokKey.c_str(), sessions[i].token);
      prefs.putString(namKey.c_str(), sessions[i].name);
    } else {
      prefs.putString(tokKey.c_str(), "");
      prefs.putString(namKey.c_str(), "");
    }
  }
  prefs.remove("tok_active");
  prefs.remove("tok_value");
  prefs.end();
}

static void loadTokensFromStorage() {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, true);
  // Migrate old single-session format
  if (prefs.getBool("tok_active", false)) {
    String oldToken = prefs.getString("tok_value", "");
    prefs.end();
    if (oldToken.length() > 0) {
      sessions[0].token = oldToken;
      sessions[0].name = "Unknown device";
      sessionCount = 1;
      saveTokensToStorage();
    }
    return;
  }
  sessionCount = min((int)prefs.getInt("s_count", 0), MAX_SESSIONS);
  for (int i = 0; i < sessionCount; i++) {
    String tokKey = "s" + String(i) + "_tok";
    String namKey = "s" + String(i) + "_nam";
    sessions[i].token = prefs.getString(tokKey.c_str(), "");
    sessions[i].name = prefs.getString(namKey.c_str(), "Unknown device");
    if (sessions[i].token.length() == 0) {
      sessionCount = i;
      break;
    }
  }
  prefs.end();
}

String getStoredDeviceName() {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, true);
  String name = prefs.getString("dev_name", MDNS_HOSTNAME);
  prefs.end();
  if (name.length() == 0) name = MDNS_HOSTNAME;
  return name;
}

static void storeDeviceName(const String& name) {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  prefs.putString("dev_name", name);
  prefs.end();
}

static String humanizeDeviceName(const String& slug) {
  String result = slug;
  bool cap = true;
  for (unsigned int i = 0; i < result.length(); i++) {
    if (result[i] == '-') { result[i] = ' '; cap = true; }
    else if (cap) { result[i] = toupper(result[i]); cap = false; }
  }
  return result;
}

int getDisplayTitleMode() {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, true);
  int mode = prefs.getInt("title_mode", 0);
  prefs.end();
  return mode;
}

static void storeDisplayTitleMode(int mode) {
  Preferences prefs;
  prefs.begin(PREFS_NAMESPACE, false);
  prefs.putInt("title_mode", mode);
  prefs.end();
}

String getDisplayTitle() {
  String name = getStoredDeviceName();
  if (name == MDNS_HOSTNAME) return "";
  int mode = getDisplayTitleMode();
  if (mode == 0) return "";
  if (mode == 1) return name + " Control";
  return humanizeDeviceName(name) + " Control";
}

static bool isValidHostname(const String& name) {
  if (name.length() < 1 || name.length() > 63) return false;
  if (name[0] == '-' || name[name.length() - 1] == '-') return false;
  for (unsigned int i = 0; i < name.length(); i++) {
    char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

void handleIdentify() {
  char chipId[9];
  snprintf(chipId, sizeof(chipId), "%08x", (uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFF));
  String hostname = getStoredDeviceName();
  SERVER_SEND(200, "application/json",
    "{\"chipId\":\"" + String(chipId) + "\",\"hostname\":\"" + hostname + "\"}");
}

void handleGetDeviceName() {
  if (!checkAuthentication()) return;
  String name = getStoredDeviceName();
  int mode = getDisplayTitleMode();
  String title = getDisplayTitle();
  if (title.length() == 0) title = "WiFi HID Control";
  String json = "{\"name\":\"" + name + "\",\"title_mode\":" + String(mode) + ",\"display_title\":\"" + title + "\"}";
  SERVER_SEND(200, "application/json", json);
}

void handleSetDeviceName() {
  if (!checkAuthentication()) return;
  if (!SERVER_HAS_ARG("name")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name\"}");
    return;
  }
  String name = SERVER_ARG("name");
  name.toLowerCase();
  if (!isValidHostname(name)) {
    SERVER_SEND(400, "application/json",
      "{\"status\":\"error\",\"message\":\"Invalid name. Use 1-63 lowercase letters, digits or hyphens; no leading/trailing hyphens.\"}");
    return;
  }
  storeDeviceName(name);
  if (SERVER_HAS_ARG("title_mode")) {
    int mode = SERVER_ARG("title_mode").toInt();
    if (mode >= 0 && mode <= 2) storeDisplayTitleMode(mode);
  }
  SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Saved \\u2014 reboot to apply\"}");
}

// Login rate limiting — non-blocking exponential backoff (no delay() calls)
static uint8_t loginFailCount = 0;
static unsigned long loginLockedUntil = 0;

static String getAuthorizationHeader() {
#if ENABLE_HTTPS
  if (httpsEnabled && secureServer.client()) return secureServer.header("Authorization");
#endif
  return server.header("Authorization");
}

static String getUserAgentHeader() {
#if ENABLE_HTTPS
  if (httpsEnabled && secureServer.client()) return secureServer.header("User-Agent");
#endif
  return server.header("User-Agent");
}

static String extractDeviceName(const String& ua) {
  if (ua.indexOf("iPhone") >= 0) return "iPhone";
  if (ua.indexOf("iPad") >= 0) return "iPad";
  if (ua.indexOf("Android") >= 0) return "Android";
  if (ua.indexOf("Windows") >= 0) return "Windows PC";
  if (ua.indexOf("Macintosh") >= 0) return "Mac";
  if (ua.indexOf("Linux") >= 0) return "Linux PC";
  if (ua.length() > 0) return "Unknown device";
  return "Device";
}

// Extract the "session" cookie value from the Cookie request header
static String getSessionCookie() {
#if ENABLE_HTTPS
  String h = (httpsEnabled && secureServer.client()) ? secureServer.header("Cookie") : server.header("Cookie");
#else
  String h = server.header("Cookie");
#endif
  int idx = h.indexOf("session=");
  if (idx == -1) return "";
  idx += 8;
  int end = h.indexOf(';', idx);
  return (end == -1) ? h.substring(idx) : h.substring(idx, end);
}

static int findSessionIndex(const String& token) {
  if (token.length() == 0) return -1;
  for (int i = 0; i < sessionCount; i++) {
    if (sessions[i].token == token) return i;
  }
  return -1;
}

static bool validateSessionToken(const String& token) {
  return findSessionIndex(token) >= 0;
}

static void addSession(const String& token, const String& name) {
  if (sessionCount < MAX_SESSIONS) {
    sessions[sessionCount].token = token;
    sessions[sessionCount].name = name;
    sessionCount++;
  } else {
    for (int i = 0; i < MAX_SESSIONS - 1; i++) sessions[i] = sessions[i + 1];
    sessions[MAX_SESSIONS - 1].token = token;
    sessions[MAX_SESSIONS - 1].name = name;
  }
}

static bool revokeSessionByToken(const String& token) {
  int idx = findSessionIndex(token);
  if (idx < 0) return false;
  for (int i = idx; i < sessionCount - 1; i++) sessions[i] = sessions[i + 1];
  sessions[sessionCount - 1].token = "";
  sessions[sessionCount - 1].name = "";
  sessionCount--;
  return true;
}

static bool revokeSessionById(const String& partialId) {
  for (int i = 0; i < sessionCount; i++) {
    if (sessions[i].token.startsWith(partialId)) return revokeSessionByToken(sessions[i].token);
  }
  return false;
}

String getContentType(String filename) {
  if (filename.endsWith(".html")) return "text/html";
  else if (filename.endsWith(".css")) return "text/css";
  else if (filename.endsWith(".js")) return "application/javascript";
  else if (filename.endsWith(".png")) return "image/png";
  else if (filename.endsWith(".jpg")) return "image/jpeg";
  else if (filename.endsWith(".ico")) return "image/x-icon";
  else if (filename.endsWith(".txt")) return "text/plain";
  else if (filename.endsWith(".pdf")) return "application/pdf";
  return "text/plain";
}

bool handleStaticFile(String path) {
  if (!storageAvailable || !storageFS) return false;

  // Default to index.html for root
  if (path == "/") path = "/index.html";

  String contentType = getContentType(path);
  
  // Try /www directory first
  String wwwPath = "/www" + path;
  if (storageFS->exists(wwwPath)) {
    File file = storageFS->open(wwwPath, "r");
    if (file) {
      SERVER_STREAM_FILE(file, contentType);
      file.close();
      return true;
    }
  }

  // Fallback to root
  if (storageFS->exists(path)) {
    File file = storageFS->open(path, "r");
    if (file) {
      SERVER_STREAM_FILE(file, contentType);
      file.close();
      return true;
    }
  }

  return false;
}

void serveStaticFile(String path, String contentType) {
  if (!handleStaticFile(path)) {
    SERVER_SEND(404, "text/plain", "File not found");
  }
}

bool checkAuthentication() {
  // 1. Bearer token (JS fetch() calls via apiFetch())
  String authHeader = getAuthorizationHeader();
  if (authHeader.startsWith("Bearer ")) {
    String token = authHeader.substring(7);
    if (validateSessionToken(token)) return true;
    SERVER_SEND(401, "application/json", "{\"status\":\"error\",\"message\":\"Invalid or expired token\"}");
    return false;
  }

  // 2. Session cookie (set by the login endpoint, sent automatically by the browser)
  if (validateSessionToken(getSessionCookie())) return true;

  // 3. HTTP Basic Auth fallback for external scripts/tools (e.g. remote-type.py)
  if (!SERVER_AUTHENTICATE(WEB_AUTH_USER, WEB_AUTH_PASS)) {
    SERVER_REQUEST_AUTH();
    return false;
  }
  return true;
}

void handleLogin() {
  if (millis() < loginLockedUntil) {
    SERVER_SEND(429, "application/json", "{\"status\":\"error\",\"message\":\"Too many failed attempts, try again later\"}");
    return;
  }
  if (SERVER_HAS_ARG("username") && SERVER_HAS_ARG("password")) {
    if (SERVER_ARG("username") == WEB_AUTH_USER && SERVER_ARG("password") == WEB_AUTH_PASS) {
      loginFailCount = 0;
      loginLockedUntil = 0;
      String token = generateToken();
      String deviceName = extractDeviceName(getUserAgentHeader());
      addSession(token, deviceName);
      saveTokensToStorage();
      SERVER_SEND_HEADER("Set-Cookie", "session=" + token + "; Path=/; HttpOnly; SameSite=Strict");
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"token\":\"" + token + "\"}");
    } else {
      loginFailCount++;
      unsigned long lockMs = min(30000UL, 1000UL << min((uint8_t)5, loginFailCount));
      loginLockedUntil = millis() + lockMs;
      SERVER_SEND(401, "application/json", "{\"status\":\"error\",\"message\":\"Invalid credentials\"}");
    }
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing username or password\"}");
  }
}

void handleLogout() {
  if (!checkAuthentication()) return;
  String token = "";
  String authHeader = getAuthorizationHeader();
  if (authHeader.startsWith("Bearer ")) {
    token = authHeader.substring(7);
  } else {
    token = getSessionCookie();
  }
  if (token.length() > 0) revokeSessionByToken(token);
  saveTokensToStorage();
  SERVER_SEND_HEADER("Set-Cookie", "session=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
  SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Logged out\"}");
}

// Re-issues the session cookie for a valid Bearer token.
// Called by auth.js when it detects the cookie was lost (e.g. browser restart).
void handleRenewSession() {
  String authHeader = getAuthorizationHeader();
  if (!authHeader.startsWith("Bearer ")) {
    SERVER_SEND(401, "application/json", "{\"status\":\"error\",\"message\":\"Bearer token required\"}");
    return;
  }
  String token = authHeader.substring(7);
  if (!validateSessionToken(token)) {
    SERVER_SEND(401, "application/json", "{\"status\":\"error\",\"message\":\"Invalid token\"}");
    return;
  }
  SERVER_SEND_HEADER("Set-Cookie", "session=" + token + "; Path=/; HttpOnly; SameSite=Strict");
  SERVER_SEND(200, "application/json", "{\"status\":\"ok\"}");
}

void handleListSessions() {
  if (!checkAuthentication()) return;
  String currentToken = "";
  String authHeader = getAuthorizationHeader();
  if (authHeader.startsWith("Bearer ")) {
    currentToken = authHeader.substring(7);
  } else {
    currentToken = getSessionCookie();
  }
  String json = "{\"count\":" + String(sessionCount) + ",\"sessions\":[";
  for (int i = 0; i < sessionCount; i++) {
    if (i > 0) json += ",";
    json += "{\"id\":\"" + sessions[i].token.substring(0, 8) + "\",";
    json += "\"name\":\"" + escapeJson(sessions[i].name) + "\",";
    json += "\"current\":" + String(sessions[i].token == currentToken ? "true" : "false") + "}";
  }
  json += "]}";
  SERVER_SEND(200, "application/json", json);
}

void handleRevokeSession() {
  if (!checkAuthentication()) return;
  if (!SERVER_HAS_ARG("id")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing id\"}");
    return;
  }
  if (revokeSessionById(SERVER_ARG("id"))) {
    saveTokensToStorage();
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Session revoked\"}");
  } else {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Session not found\"}");
  }
}

void handleRevokeAllSessions() {
  if (!checkAuthentication()) return;
  sessionCount = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) { sessions[i].token = ""; sessions[i].name = ""; }
  saveTokensToStorage();
  SERVER_SEND_HEADER("Set-Cookie", "session=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
  SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"All sessions revoked\"}");
}

// HTML pages require a valid session cookie to prevent device-purpose fingerprinting.
// Non-HTML assets (auth.js, style.css, favicon) are served freely — they are needed
// by the login gate itself and reveal nothing about the device's functionality.
void handleNotFound() {
  String path = server.uri();
#if ENABLE_HTTPS
  if (httpsEnabled && secureServer.client()) {
    path = secureServer.uri();
  }
#endif

  if (path == "/" || path.endsWith(".html")) {
    if (!validateSessionToken(getSessionCookie())) {
      // Serve a minimal login gate — just enough to load auth.js which shows the form
      SERVER_SEND(200, "text/html",
        "<!DOCTYPE html><html><head>"
        "<meta charset='UTF-8'>"
        "<meta name='viewport' content='width=device-width,initial-scale=1'>"
        "<link rel='icon' type='image/png' href='/favicon.png'>"
        "<script src='/auth.js'></script>"
        "</head><body></body></html>");
      return;
    }
  }

  if (handleStaticFile(path)) return;
  SERVER_SEND(404, "text/plain", "File not found: " + path);
}

void setupWebServer() {
  // Restore persisted sessions so logins survive device reboots
  loadTokensFromStorage();

  // Collect headers needed for token auth, session cookie, and device name
  const char* collectHeaders[] = {"Authorization", "Cookie", "User-Agent"};
  server.collectHeaders(collectHeaders, 3);

  // Register API routes on HTTP server
  server.on("/api/identify", HTTP_GET, handleIdentify);
  server.on("/api/login", HTTP_POST, handleLogin);
  server.on("/api/logout", HTTP_POST, handleLogout);
  server.on("/api/renew-session", HTTP_POST, handleRenewSession);
  server.on("/api/sessions", HTTP_GET, handleListSessions);
  server.on("/api/sessions/revoke", HTTP_POST, handleRevokeSession);
  server.on("/api/sessions/revoke-all", HTTP_POST, handleRevokeAllSessions);
  server.on("/api/device-name", HTTP_GET, handleGetDeviceName);
  server.on("/api/device-name", HTTP_POST, handleSetDeviceName);
  server.on("/api/command", HTTP_POST, handleCommand);
  server.on("/api/script", HTTP_POST, handleScript);
  server.on("/api/jiggler", HTTP_GET, handleJiggler);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/wifi", HTTP_GET, handleGetWiFi);
  server.on("/api/wifi", HTTP_POST, handleSetWiFi);
  server.on("/api/wifi/delete", HTTP_POST, handleDeleteWiFi);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/scripts", HTTP_GET, handleListScripts);
  server.on("/api/scripts", HTTP_POST, handleSaveScript);
  server.on("/api/scripts/load", HTTP_POST, handleLoadScript);
  server.on("/api/scripts/delete", HTTP_POST, handleDeleteScript);
  server.on("/api/quickactions", HTTP_GET, handleListQuickActions);
  server.on("/api/quickactions", HTTP_POST, handleSaveQuickAction);
  server.on("/api/quickactions/delete", HTTP_POST, handleDeleteQuickAction);
  server.on("/api/quickactions/reorder", HTTP_POST, handleReorderQuickActions);
  server.on("/api/quickscripts", HTTP_GET, handleListQuickScripts);
  server.on("/api/quickscripts", HTTP_POST, handleSaveQuickScript);
  server.on("/api/quickscripts/delete", HTTP_POST, handleDeleteQuickScript);
  server.on("/api/customos", HTTP_GET, handleListCustomOS);
  server.on("/api/customos", HTTP_POST, handleSaveCustomOS);
  server.on("/api/customos/delete", HTTP_POST, handleDeleteCustomOS);
  server.on("/api/files", HTTP_GET, handleListFiles);
  server.on("/api/files/upload", HTTP_POST, handleFileUploadDone, handleFileUpload);
  server.on("/api/files/delete", HTTP_POST, handleFileDelete);
  server.on("/api/files/download", HTTP_GET, handleFileDownload);
  server.on("/api/files/create_dir", HTTP_POST, handleCreateDir);

  // Catch-all: HTML pages are cookie-gated; non-HTML assets served freely
  server.onNotFound(handleNotFound);

  server.begin();
  Serial.println("HTTP server started on port 80");

#if ENABLE_HTTPS
  // Try to initialize HTTPS server
  Serial.println("Initializing HTTPS server...");

  static BearSSL::X509List serverCert(server_cert, server_cert_len);
  static BearSSL::PrivateKey serverKey(server_key, server_key_len);
  secureServer.getServer().setRSACert(&serverCert, &serverKey);

  const char* secureCollectHeaders[] = {"Authorization", "Cookie", "User-Agent"};
  secureServer.collectHeaders(secureCollectHeaders, 3);

  // Register API routes on HTTPS server
  secureServer.on("/api/identify", HTTP_GET, handleIdentify);
  secureServer.on("/api/login", HTTP_POST, handleLogin);
  secureServer.on("/api/logout", HTTP_POST, handleLogout);
  secureServer.on("/api/renew-session", HTTP_POST, handleRenewSession);
  secureServer.on("/api/sessions", HTTP_GET, handleListSessions);
  secureServer.on("/api/sessions/revoke", HTTP_POST, handleRevokeSession);
  secureServer.on("/api/sessions/revoke-all", HTTP_POST, handleRevokeAllSessions);
  secureServer.on("/api/device-name", HTTP_GET, handleGetDeviceName);
  secureServer.on("/api/device-name", HTTP_POST, handleSetDeviceName);
  secureServer.on("/api/command", HTTP_POST, handleCommand);
  secureServer.on("/api/script", HTTP_POST, handleScript);
  secureServer.on("/api/jiggler", HTTP_GET, handleJiggler);
  secureServer.on("/api/status", HTTP_GET, handleStatus);
  secureServer.on("/api/wifi", HTTP_GET, handleGetWiFi);
  secureServer.on("/api/wifi", HTTP_POST, handleSetWiFi);
  secureServer.on("/api/wifi/delete", HTTP_POST, handleDeleteWiFi);
  secureServer.on("/api/scan", HTTP_GET, handleScan);
  secureServer.on("/api/scripts", HTTP_GET, handleListScripts);
  secureServer.on("/api/scripts", HTTP_POST, handleSaveScript);
  secureServer.on("/api/scripts/load", HTTP_POST, handleLoadScript);
  secureServer.on("/api/scripts/delete", HTTP_POST, handleDeleteScript);
  secureServer.on("/api/quickactions", HTTP_GET, handleListQuickActions);
  secureServer.on("/api/quickactions", HTTP_POST, handleSaveQuickAction);
  secureServer.on("/api/quickactions/delete", HTTP_POST, handleDeleteQuickAction);
  secureServer.on("/api/quickactions/reorder", HTTP_POST, handleReorderQuickActions);
  secureServer.on("/api/quickscripts", HTTP_GET, handleListQuickScripts);
  secureServer.on("/api/quickscripts", HTTP_POST, handleSaveQuickScript);
  secureServer.on("/api/quickscripts/delete", HTTP_POST, handleDeleteQuickScript);
  secureServer.on("/api/customos", HTTP_GET, handleListCustomOS);
  secureServer.on("/api/customos", HTTP_POST, handleSaveCustomOS);
  secureServer.on("/api/customos/delete", HTTP_POST, handleDeleteCustomOS);
  secureServer.on("/api/files", HTTP_GET, handleListFiles);
  secureServer.on("/api/files/upload", HTTP_POST, handleFileUploadDone, handleFileUpload);
  secureServer.on("/api/files/delete", HTTP_POST, handleFileDelete);
  secureServer.on("/api/files/download", HTTP_GET, handleFileDownload);
  secureServer.on("/api/files/create_dir", HTTP_POST, handleCreateDir);

  // Secure catch-all
  secureServer.onNotFound(handleNotFound);

  secureServer.begin();
  httpsEnabled = true;
  Serial.println("HTTPS server started on port 443");
#else
  Serial.println("HTTPS is disabled (set ENABLE_HTTPS=1 in config.h to enable)");
#endif
}

void handleWebClients() {
  server.handleClient();
#if ENABLE_HTTPS
  if (httpsEnabled) {
    secureServer.handleClient();
  }
#endif
}

void handleCommand() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("cmd")) {
    String cmd = SERVER_ARG("cmd");
    processHIDCommand(cmd);
    
    // Only log typed text to display history
    if (cmd.startsWith("TYPE_DELAY:")) {
      int separatorPos = cmd.indexOf(':', 11);
      if (separatorPos > 11) {
        displayAction("Type: " + cmd.substring(separatorPos + 1));
      }
    }
    else if (cmd.startsWith("TYPELN_DELAY:")) {
      int separatorPos = cmd.indexOf(':', 13);
      if (separatorPos > 13) {
        displayAction("TypeLn: " + cmd.substring(separatorPos + 1));
      }
    }
    else if (cmd.startsWith("TYPE:")) {
      displayAction("Type: " + cmd.substring(5));
    } 
    else if (cmd.startsWith("TYPELN:")) {
      displayAction("TypeLn: " + cmd.substring(7));
    }

    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Command sent\"}");
  } else {
    SERVER_SEND(400, "application/json", "{status:error,message:Missing cmd parameter}");
  }
}

void handleScript() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("script")) {
    String script = SERVER_ARG("script");
    executeDuckyScript(script);
    
    // Check if name is provided for logging
    if (SERVER_HAS_ARG("name")) {
      String name = SERVER_ARG("name");
      displayAction("Script: " + name);
    } else {
      displayAction("Script executed");
    }
    
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Script executed\"}");
  } else {
    SERVER_SEND(400, "application/json", "{status:error,message:Missing script parameter}");
  }
}

void handleJiggler() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("enable")) {
    String enable = SERVER_ARG("enable");
    if (enable == "1") {
      // Get jiggler parameters (with defaults if not provided)
      String type = SERVER_HAS_ARG("type") ? SERVER_ARG("type") : "simple";
      String diameter = SERVER_HAS_ARG("diameter") ? SERVER_ARG("diameter") : "2";
      String delay = SERVER_HAS_ARG("delay") ? SERVER_ARG("delay") : "2000";

      // Send command with all parameters: JIGGLE_ON <type> <diameter> <delay>
      String command = "JIGGLE_ON " + type + " " + diameter + " " + delay;
      processHIDCommand(command);
      displayAction("Jiggler ON");
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"enabled\":true}");
    } else {
      processHIDCommand("JIGGLE_OFF");
      displayAction("Jiggler OFF");
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"enabled\":false}");
    }
  } else {
    SERVER_SEND(400, "application/json", "{status:error,message:Missing enable parameter}");
  }
}

void handleStatus() {
  if (!checkAuthentication()) return;
  String json = "{";
  json += "\"wifi_mode\":\"" + String(isAPMode ? "AP" : "Station") + "\",";
  json += "\"ssid\":\"" + (isAPMode ? String(AP_SSID) : currentSSID) + "\",";
  json += "\"ip\":\"" + (isAPMode ? "192.168.4.1" : WiFi.localIP().toString()) + "\",";
  json += "\"connected\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false") + ",";
  json += "\"hostname\":\"" + getStoredDeviceName() + ".local\"";
  json += "}";
  SERVER_SEND(200, "application/json", json);
}

void handleGetWiFi() {
  if (!checkAuthentication()) return;
  String json = "{";
  json += "\"ssid\":\"" + currentSSID + "\",";
  json += "\"mode\":\"" + String(isAPMode ? "AP" : "Station") + "\",";
  json += "\"networks\":[";
  for (int i = 0; i < knownNetworks.size(); i++) {
    if (i > 0) json += ",";
    json += "{";
    json += "\"ssid\":\"" + escapeJson(knownNetworks[i].ssid) + "\"";
    json += "}";
  }
  json += "],";
  json += "\"max_networks\":" + String(MAX_WIFI_NETWORKS);
  json += "}";
  SERVER_SEND(200, "application/json", json);
}

void handleSetWiFi() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("ssid") && SERVER_HAS_ARG("password")) {
    String ssid = SERVER_ARG("ssid");
    String password = SERVER_ARG("password");

    if (addWifiNetwork(ssid, password)) {
      displayAction("WiFi saved: " + ssid);
      String json = "{\"status\":\"ok\",\"message\":\"WiFi credentials saved.\"}";
      SERVER_SEND(200, "application/json", json);
    } else {
      String json = "{\"status\":\"error\",\"message\":\"Maximum number of WiFi networks reached (" + String(MAX_WIFI_NETWORKS) + ")\"}";
      SERVER_SEND(400, "application/json", json);
    }
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing parameters\"}");
  }
}

void handleDeleteWiFi() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("ssid")) {
    String ssid = SERVER_ARG("ssid");
    int index = -1;
    for (int i = 0; i < knownNetworks.size(); i++) {
      if (knownNetworks[i].ssid == ssid) {
        index = i;
        break;
      }
    }

    if (index != -1) {
      deleteWiFiNetwork(index);
      displayAction("WiFi deleted: " + ssid);
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"WiFi network deleted\"}");
    } else {
      SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"WiFi network not found\"}");
    }
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing ssid parameter\"}");
  }
}

void handleScan() {
  if (!checkAuthentication()) return;
  int n = WiFi.scanNetworks();
  String json = "[";

  for (int i = 0; i < n; i++) {
    if (i > 0) json += ",";
    json += "{";
    json += "\"ssid\":\"" + WiFi.SSID(i) + "\",";
    json += "\"rssi\":" + String(WiFi.RSSI(i)) + ",";
    json += "\"encryption\":" + String(WiFi.encryptionType(i));
    json += "}";
  }

  json += "]";
  SERVER_SEND(200, "application/json", json);
}

// Script API Handlers
void handleListScripts() {
  if (!checkAuthentication()) return;
  String json = "[";
  bool first = true;

  // Check if Storage is available
  if (storageAvailable && storageFS) {
    // Iterate through all files
    File root = storageFS->open("/");
    File file = root.openNextFile();
    while (file) {
      String filename = String(file.name());

      // Remove leading slash if present
      if (filename.startsWith("/")) {
        filename = filename.substring(1);
      }

      // Check if it's a script file (starts with "scripts_")
      if (filename.startsWith("scripts_") && filename.endsWith(".txt")) {
        if (!first) json += ",";
        first = false;

        String name = getScriptNameFromFilename(filename);
        json += "{";
        json += "\"name\":\"" + escapeJson(name) + "\"";
        json += "}";
      }
      file = root.openNextFile();
    }
  }

  json += "]";
  SERVER_SEND(200, "application/json", json);
}

void handleSaveScript() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("name") && SERVER_HAS_ARG("script")) {
    String name = SERVER_ARG("name");
    String script = SERVER_ARG("script");

    if (name.length() == 0) {
      SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Script name cannot be empty\"}");
      return;
    }

    if (name.length() > MAX_SCRIPT_NAME_LEN) {
      SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Script name too long\"}");
      return;
    }

    if (saveScriptToFile(name, script)) {
      displayAction("Saved: " + name);
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Script saved\"}");
    } else {
      SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to save script\"}");
    }
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name or script parameter\"}");
  }
}

void handleLoadScript() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("name")) {
    String name = SERVER_ARG("name");
    String script = loadScriptFromFile(name);

    if (script.length() == 0) {
      SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Script not found\"}");
      return;
    }

    displayAction("Loaded: " + name);

    String json = "{";
    json += "\"status\":\"ok\",";
    json += "\"name\":\"" + escapeJson(name) + "\",";
    json += "\"script\":\"" + escapeJson(script) + "\"";
    json += "}";

    SERVER_SEND(200, "application/json", json);
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name parameter\"}");
  }
}

void handleDeleteScript() {
  if (!checkAuthentication()) return;
  if (SERVER_HAS_ARG("name")) {
    String name = SERVER_ARG("name");

    if (deleteScriptFile(name)) {
      displayAction("Deleted: " + name);
      SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Script deleted\"}");
    } else {
      SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Script not found\"}");
    }
  } else {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name parameter\"}");
  }
}

// Quick Actions Management Handlers

void handleListQuickActions() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing os parameter\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String content = loadQuickActions(os);

  String json = "[";
  if (content.length() > 0) {
    bool first = true;
    int startPos = 0;
    int endPos;

    while ((endPos = content.indexOf('\n', startPos)) != -1) {
      String line = content.substring(startPos, endPos);
      if (line.length() > 0) {
        // Parse line: cmd|label|desc|class
        int pipe1 = line.indexOf('|');
        int pipe2 = line.indexOf('|', pipe1 + 1);
        int pipe3 = line.indexOf('|', pipe2 + 1);

        if (pipe1 > 0 && pipe2 > pipe1 && pipe3 > pipe2) {
          String cmd = line.substring(0, pipe1);
          String label = line.substring(pipe1 + 1, pipe2);
          String desc = line.substring(pipe2 + 1, pipe3);
          String btnClass = line.substring(pipe3 + 1);

          if (!first) json += ",";
          first = false;

          json += "{";
          json += "\"cmd\":\"" + escapeJson(cmd) + "\",";
          json += "\"label\":\"" + escapeJson(label) + "\",";
          json += "\"desc\":\"" + escapeJson(desc) + "\",";
          json += "\"class\":\"" + escapeJson(btnClass) + "\"";
          json += "}";
        }
      }
      startPos = endPos + 1;
    }
  }

  json += "]";
  SERVER_SEND(200, "application/json", json);
}

void handleSaveQuickAction() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os") || !SERVER_HAS_ARG("cmd") || !SERVER_HAS_ARG("label") ||
      !SERVER_HAS_ARG("desc") || !SERVER_HAS_ARG("class")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing required parameters\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String cmd = SERVER_ARG("cmd");
  String label = SERVER_ARG("label");
  String desc = SERVER_ARG("desc");
  String btnClass = SERVER_ARG("class");

  if (cmd.length() == 0 || label.length() == 0) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Command and label cannot be empty\"}");
    return;
  }

  if (saveQuickAction(os, cmd, label, desc, btnClass)) {
    displayAction("Quick action saved");
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Quick action saved\"}");
  } else {
    SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to save quick action\"}");
  }
}

void handleDeleteQuickAction() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os") || !SERVER_HAS_ARG("cmd")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing os or cmd parameter\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String cmd = SERVER_ARG("cmd");

  if (deleteQuickAction(os, cmd)) {
    displayAction("Quick action deleted");
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Quick action deleted\"}");
  } else {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Quick action not found\"}");
  }
}

// Custom OS Management Handlers

void handleListCustomOS() {
  if (!checkAuthentication()) return;

  String content = loadCustomOSList();

  String json = "[";
  if (content.length() > 0) {
    bool first = true;
    int startPos = 0;
    int endPos;

    while ((endPos = content.indexOf('\n', startPos)) != -1) {
      String line = content.substring(startPos, endPos);
      if (line.length() > 0) {
        if (!first) json += ",";
        first = false;
        json += "\"" + escapeJson(line) + "\"";
      }
      startPos = endPos + 1;
    }
  }

  json += "]";
  SERVER_SEND(200, "application/json", json);
}

void handleSaveCustomOS() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("name")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name parameter\"}");
    return;
  }

  String osName = SERVER_ARG("name");

  if (osName.length() == 0) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"OS name cannot be empty\"}");
    return;
  }

  // Check if it's a default OS
  if (osName == "Windows" || osName == "MacOS" || osName == "Linux") {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Cannot add default OS as custom\"}");
    return;
  }

  if (addCustomOS(osName)) {
    displayAction("Custom OS added: " + osName);
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Custom OS added\"}");
  } else {
    SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to add custom OS\"}");
  }
}

void handleDeleteCustomOS() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("name")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name parameter\"}");
    return;
  }

  String osName = SERVER_ARG("name");

  if (deleteCustomOS(osName)) {
    displayAction("Custom OS deleted: " + osName);
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Custom OS deleted\"}");
  } else {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Custom OS not found\"}");
  }
}

// Quick Actions Reordering Handler

void handleReorderQuickActions() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os") || !SERVER_HAS_ARG("order")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing os or order parameter\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String order = SERVER_ARG("order"); // Comma-separated list of cmd values

  // Load existing actions
  String content = loadQuickActions(os);
  if (content.length() == 0) {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"No actions found for this OS\"}");
    return;
  }

  // Parse order list
  String newContent = "";
  int orderStart = 0;
  int orderEnd;

  while ((orderEnd = order.indexOf(',', orderStart)) != -1) {
    String cmd = order.substring(orderStart, orderEnd);
    cmd.trim();

    // Find this action in content and add it
    int startPos = 0;
    int endPos;
    while ((endPos = content.indexOf('\n', startPos)) != -1) {
      String line = content.substring(startPos, endPos);
      if (line.startsWith(cmd + "|")) {
        newContent += line + "\n";
        break;
      }
      startPos = endPos + 1;
    }

    orderStart = orderEnd + 1;
  }

  // Handle last cmd in order
  if (orderStart < order.length()) {
    String cmd = order.substring(orderStart);
    cmd.trim();

    int startPos = 0;
    int endPos;
    while ((endPos = content.indexOf('\n', startPos)) != -1) {
      String line = content.substring(startPos, endPos);
      if (line.startsWith(cmd + "|")) {
        newContent += line + "\n";
        break;
      }
      startPos = endPos + 1;
    }
  }

  // Save reordered content
  String filename = String("/quickactions_") + os + ".txt";
  filename.replace(" ", "_");

  if (storageAvailable && storageFS) {
    File file = storageFS->open(filename, "w");
    if (!file) {
      SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to save reordered actions\"}");
      return;
    }

    file.print(newContent);
    file.close();
  }

  displayAction("Quick actions reordered");
  SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Actions reordered\"}");
}

// Quick Scripts Management Handlers

void handleManageScripts() {
  if (!checkAuthentication()) return;
  serveStaticFile("/manage-scripts.html", "text/html");
}

void handleTrackpadFullscreen() {
  if (!checkAuthentication()) return;
  serveStaticFile("/trackpad-fullscreen.html", "text/html");
}

void handleListQuickScripts() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing os parameter\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String content = loadQuickScripts(os);

  String json = "[";
  if (content.length() > 0) {
    bool first = true;
    int startPos = 0;
    int endPos;

    while ((endPos = content.indexOf('\n', startPos)) != -1) {
      String line = content.substring(startPos, endPos);
      if (line.length() > 0) {
        // Parse line: id|label|script|class
        int pipe1 = line.indexOf('|');
        int pipe2 = line.indexOf('|', pipe1 + 1);
        int pipe3 = line.indexOf('|', pipe2 + 1);

        if (pipe1 > 0 && pipe2 > pipe1 && pipe3 > pipe2) {
          String id = line.substring(0, pipe1);
          String label = line.substring(pipe1 + 1, pipe2);
          String script = line.substring(pipe2 + 1, pipe3);
          String btnClass = line.substring(pipe3 + 1);

          // Unescape newlines
          script.replace("\\n", "\n");

          if (!first) json += ",";
          first = false;

          json += "{";
          json += "\"id\":\"" + escapeJson(id) + "\",";
          json += "\"label\":\"" + escapeJson(label) + "\",";
          json += "\"script\":\"" + escapeJson(script) + "\",";
          json += "\"class\":\"" + escapeJson(btnClass) + "\"";
          json += "}";
        }
      }
      startPos = endPos + 1;
    }
  }

  json += "]";
  SERVER_SEND(200, "application/json", json);
}

void handleSaveQuickScript() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os") || !SERVER_HAS_ARG("id") || !SERVER_HAS_ARG("label") ||
      !SERVER_HAS_ARG("script") || !SERVER_HAS_ARG("class")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing required parameters\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String id = SERVER_ARG("id");
  String label = SERVER_ARG("label");
  String script = SERVER_ARG("script");
  String btnClass = SERVER_ARG("class");

  if (id.length() == 0 || label.length() == 0 || script.length() == 0) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"ID, label, and script cannot be empty\"}");
    return;
  }

  if (saveQuickScript(os, id, label, script, btnClass)) {
    displayAction("Quick script saved");
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Quick script saved\"}");
  } else {
    SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to save quick script\"}");
  }
}

void handleDeleteQuickScript() {
  if (!checkAuthentication()) return;

  if (!SERVER_HAS_ARG("os") || !SERVER_HAS_ARG("id")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing os or id parameter\"}");
    return;
  }

  String os = SERVER_ARG("os");
  String id = SERVER_ARG("id");

  if (deleteQuickScript(os, id)) {
    displayAction("Quick script deleted");
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Quick script deleted\"}");
  } else {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Quick script not found\"}");
  }
}

// File Management Handlers

void handleManageFiles() {
  if (!checkAuthentication()) return;
  serveStaticFile("/manage-files.html", "text/html");
}

void handleListFiles() {
  if (!checkAuthentication()) return;

  if (!storageAvailable || !storageFS) {
    SERVER_SEND(503, "application/json", "{\"status\":\"error\",\"message\":\"Storage not available\"}");
    return;
  }

  String path = "/";
  if (SERVER_HAS_ARG("path")) {
    path = SERVER_ARG("path");
  }
  
  if (!path.startsWith("/")) path = "/" + path;
  if (!storageFS->exists(path)) {
     SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"Path not found\"}");
     return;
  }

  size_t totalBytes = 0;
  size_t usedBytes = 0;
  getFilesystemInfo(totalBytes, usedBytes);

  String json = "{";
  json += "\"path\":\"" + escapeJson(path) + "\",";
  json += "\"filesystem\":{";
  json += "\"total\":" + String(totalBytes) + ",";
  json += "\"used\":" + String(usedBytes) + ",";
  json += "\"free\":" + String(totalBytes - usedBytes);
  json += "},";
  json += "\"files\":[";

  // Iterate through files in directory
  File root = storageFS->open(path);
  if (!root || !root.isDirectory()) {
      SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to open directory\"}");
      return;
  }

  File file = root.openNextFile();
  bool first = true;

  while (file) {
    if (!first) json += ",";
    first = false;

    String filename = String(file.name());
    // Ensure filename is a full path. Some FS return just the name.
    if (!filename.startsWith("/")) {
        String fullPath = path;
        if (!fullPath.endsWith("/")) fullPath += "/";
        fullPath += filename;
        filename = fullPath;
    }

    bool isDir = file.isDirectory();
    size_t filesize = isDir ? 0 : file.size();

    json += "{";
    json += "\"name\":\"" + escapeJson(filename) + "\",";
    json += "\"size\":" + String(filesize) + ",";
    json += "\"is_dir\":" + String(isDir ? "true" : "false");
    json += "}";

    file = root.openNextFile();
  }

  json += "]}";
  SERVER_SEND(200, "application/json", json);
}

void handleCreateDir() {
  if (!checkAuthentication()) return;
  
  if (!storageAvailable || !storageFS) {
    SERVER_SEND(503, "application/json", "{\"status\":\"error\",\"message\":\"Storage not available\"}");
    return;
  }

  if (!SERVER_HAS_ARG("path")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing path parameter\"}");
    return;
  }
  
  String path = SERVER_ARG("path");
  if (!path.startsWith("/")) path = "/" + path;
  
  if (storageFS->exists(path)) {
     SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Directory already exists\"}");
     return;
  }
  
  if (storageFS->mkdir(path)) {
     SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Directory created\"}");
  } else {
     SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to create directory\"}");
  }
}

// Global variable for file upload
File uploadFile;

void handleFileUpload() {
  if (!checkAuthentication()) return;

  HTTPUpload& upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    String filename = upload.filename;
    if (filename.length() == 0) {
      Serial.println("Upload error: No filename");
      return;
    }

    // Check if path parameter exists to upload to specific directory
    String path = "/";
    if (SERVER_HAS_ARG("path")) {
        path = SERVER_ARG("path");
        if (!path.endsWith("/")) path += "/";
    }
    
    // Combine path and filename
    String fullPath = path + filename;

    // Sanitize filename and ensure it starts with /
    fullPath = sanitizeFilename(fullPath);

    Serial.println("Upload start: " + fullPath);

    // Check available space (rough estimate)
    if (!hasAvailableSpace(100000)) { // Reserve 100KB minimum
      Serial.println("Upload error: Insufficient space");
      return;
    }

    // Open file for writing
    if (storageAvailable && storageFS) {
      uploadFile = storageFS->open(fullPath, "w");
      if (!uploadFile) {
        Serial.println("Upload error: Failed to open file for writing");
      }
    }
  }
  else if (upload.status == UPLOAD_FILE_WRITE) {
    // Write chunk to file
    if (uploadFile) {
      uploadFile.write(upload.buf, upload.currentSize);
      Serial.print(".");
    }
  }
  else if (upload.status == UPLOAD_FILE_END) {
    // Close file
    if (uploadFile) {
      uploadFile.close();
      Serial.println("\nUpload complete: " + String(upload.totalSize) + " bytes");
      displayAction("File uploaded: " + upload.filename);
    }
  }
}

void handleFileUploadDone() {
  if (!checkAuthentication()) return;

  HTTPUpload& upload = server.upload();

  if (upload.status == UPLOAD_FILE_END) {
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"File uploaded successfully\"}");
  } else {
    SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Upload failed\"}");
  }
}

void handleFileDelete() {
  if (!checkAuthentication()) return;

  if (!storageAvailable || !storageFS) {
    SERVER_SEND(503, "application/json", "{\"status\":\"error\",\"message\":\"Storage not available\"}");
    return;
  }

  if (!SERVER_HAS_ARG("name")) {
    SERVER_SEND(400, "application/json", "{\"status\":\"error\",\"message\":\"Missing name parameter\"}");
    return;
  }

  String filename = SERVER_ARG("name");

  // Ensure filename starts with /
  if (!filename.startsWith("/")) {
    filename = "/" + filename;
  }

  if (!storageFS->exists(filename)) {
    SERVER_SEND(404, "application/json", "{\"status\":\"error\",\"message\":\"File not found\"}");
    return;
  }

  File file = storageFS->open(filename);
  bool isDir = file && file.isDirectory();
  file.close();

  bool success = false;
  if (isDir) {
      success = storageFS->rmdir(filename);
  } else {
      success = storageFS->remove(filename);
  }

  if (success) {
    Serial.println("Deleted: " + filename);
    displayAction("Deleted: " + filename);
    SERVER_SEND(200, "application/json", "{\"status\":\"ok\",\"message\":\"Item deleted\"}");
  } else {
    SERVER_SEND(500, "application/json", "{\"status\":\"error\",\"message\":\"Failed to delete item (dir must be empty)\"}");
  }
}

void handleFileDownload() {
  if (!checkAuthentication()) return;

  if (!storageAvailable || !storageFS) {
    SERVER_SEND(503, "text/plain", "Storage not available");
    return;
  }

  if (!SERVER_HAS_ARG("name")) {
    SERVER_SEND(400, "text/plain", "Missing name parameter");
    return;
  }

  String filename = SERVER_ARG("name");

  // Ensure filename starts with /
  if (!filename.startsWith("/")) {
    filename = "/" + filename;
  }

  if (!storageFS->exists(filename)) {
    SERVER_SEND(404, "text/plain", "File not found");
    return;
  }

  File file = storageFS->open(filename, "r");
  if (!file) {
    SERVER_SEND(500, "text/plain", "Failed to open file");
    return;
  }
  
  if (file.isDirectory()) {
     file.close();
     SERVER_SEND(400, "text/plain", "Cannot download directory");
     return;
  }

  // Get clean filename (without path) for Content-Disposition
  String cleanFilename = filename;
  int lastSlash = filename.lastIndexOf('/');
  if (lastSlash >= 0) {
    cleanFilename = filename.substring(lastSlash + 1);
  }

  // Set Content-Disposition header for download
  String contentDisposition = "attachment; filename=\"" + cleanFilename + "\"";

#if ENABLE_HTTPS
  if (httpsEnabled && secureServer.client()) {
    secureServer.sendHeader("Content-Disposition", contentDisposition);
    secureServer.streamFile(file, "application/octet-stream");
  } else {
    server.sendHeader("Content-Disposition", contentDisposition);
    server.streamFile(file, "application/octet-stream");
  }
#else
  server.sendHeader("Content-Disposition", contentDisposition);
  server.streamFile(file, "application/octet-stream");
#endif

  file.close();
  Serial.println("File downloaded: " + filename);
}
