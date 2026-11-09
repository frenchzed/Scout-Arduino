// Import Motor Definitions from ino
extern const int MotorLeftForward; // LF GPIO Pin
extern const int MotorRightForward; // RF GPIO Pin
extern const int MotorLeftReverse; // LR GPIO Pin
extern const int MotorRightReverse; // RR GPIO Pin
extern const int LEDPIN; // LED GPIO Pin

// Motor PWM duty, out of 65536: speed is the page's speed setting (0-8) times endpoint, so 8 is about 98 %.
int endpoint = 8000;
int speed = 8 * endpoint;
int trim = 0;
int lights = 0; // Headlight brightness (0-255), off until set from the page. Also used by setup() after the ready blink
unsigned long heartbeat = 0; // millis() of the last command, for the failsafe

// Libraries. Updated for ESP32 Arduino core 3.x
#include <esp32-hal-ledc.h> 
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_camera.h"
#include "Arduino.h"
#include <mutex>
#include <atomic>
#include "esp_random.h"
#include <Preferences.h>
#include <WiFi.h>
#include "esp_system.h"
#include <Update.h>
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "mbedtls/base64.h"

// Bluetooth controllers, in gamepad.cpp
extern const bool ControllersBuiltIn;
bool pairController();
bool forgetControllers();
bool controllerName(int i, char *out, size_t len, int *signal);
int pairingLeft();

// Wi-Fi state, from startWiFi() in the ino
extern const char* apName;
extern const char* apPassword;
extern const char* hostname;
extern const char* pagePassword;
extern String wifiHome;
extern bool wifiFallback;

// Resolution slider positions 0-6, as in upstream v2.3 on core 1.0.6.
// Mapped by name because core 3.x inserted sizes (128X128, 320X320) into framesize_t, shifting the numbers.
// The camera is initialised at the last (largest) entry so its buffers fit every choice, see setup().
static const framesize_t FrameSizes[] = {
  FRAMESIZE_96X96, FRAMESIZE_QQVGA, FRAMESIZE_QCIF, FRAMESIZE_HQVGA, FRAMESIZE_240X240, FRAMESIZE_QVGA, FRAMESIZE_CIF
};
static const int FrameSizeCount = sizeof(FrameSizes) / sizeof(FrameSizes[0]);

// Stream Encoding
#define PART_BOUNDARY "123456789000000000000987654321"
static const char* _STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* _STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char* _STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";
httpd_handle_t stream_httpd = NULL;
httpd_handle_t camera_httpd = NULL;

// Access token, a new random one on every boot. The page gets it when it's served and adds it to every request,
// so other web sites open in the same browser can't drive the Scout or watch the camera (they can't read the page).
// It doesn't stop someone who can load the page themselves: use a Wi-Fi password for that.
static char token[33];
static const char* TOKEN_MARKER = "%TOKEN%"; // Replaced with the token when index.html is served

// True if given is the token. Compares the whole buffers, so the time taken doesn't depend on where they differ.
static bool isToken(const char *given){
    char padded[sizeof(token)] = {0,};
    if (strlen(given) < sizeof(token)) strcpy(padded, given);
    unsigned char diff = 0;
    for (size_t i = 0; i < sizeof(token); i++) diff |= padded[i] ^ token[i]; // Includes the terminator, so length counts
    return !diff && token[0];
}

// True if the request's query has token=<token>.
static bool tokenMatches(httpd_req_t *req){
    char query[128];
    char given[sizeof(token)] = {0,};
    size_t len = httpd_req_get_url_query_len(req);
    if (len == 0 || len >= sizeof(query) ||
        httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "token", given, sizeof(given)) != ESP_OK) { // Also fails if too long
        given[0] = 0;
    }
    return isToken(given);
}

// Sends 403 and returns false unless the request's query has token=<token>.
static bool checkToken(httpd_req_t *req){
    if (tokenMatches(req)) return true;
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Missing or old token, reload the page");
    return false;
}

int64_t cameraWake(); // Scout32MX1508.ino: the camera sleeps while unused, call these around any use
void cameraDone();

// A good frame since the camera woke up. Skips frames from before it slept, which can still be waiting in its buffers,
// and frames started less than WakeSettleUs after it woke, while the sensor readjusts its exposure and colours: measured
// at QVGA, they go from dark and blue to bright and pink, and are steady after about 450 ms. The sensor sends a frame
// every 16 ms or more, so 100 tries cover it.
static const int64_t WakeSettleUs = 500000;
static camera_fb_t *freshFrame(int64_t woke){
    for (int i = 0; i < 100; i++) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb || (int64_t)fb->timestamp.tv_sec * 1000000 + fb->timestamp.tv_usec >= woke + WakeSettleUs) return fb;
        esp_camera_fb_return(fb);
    }
    return esp_camera_fb_get();
}

static esp_err_t capture_handler(httpd_req_t *req){
    if (!checkToken(req)) return ESP_FAIL;
    camera_fb_t * fb = NULL;
    esp_err_t res = ESP_OK;

    fb = freshFrame(cameraWake());
    if (!fb) {
        cameraDone();
        Serial.println("Camera capture failed");
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");

    // Always JPEG: the camera is set up for it in setup(). Converting other formats would take 8 KB of internal
    // memory for the encoder's tables.
    res = httpd_resp_send(req, (const char *)fb->buf, fb->len);
    esp_camera_fb_return(fb);
    cameraDone();
    return res;
}

// Live stats for the page's Status section. sampleStats() updates them once a second, from loop().
static std::atomic<uint32_t> framesSent{0}, videoBytes{0}; // Counted by stream_handler(), wrapping around is fine
static unsigned failsafeStops = 0; // Since boot, under motorLock
static std::mutex statsLock;
static struct {
    float temp = NAN, tempMax = NAN; // Chip temperature in °C, now and its peak since boot
    int cpu[2] = {0, 0};             // Load of each core, in %
    float fps = 0;                   // Video frames sent per second
    uint32_t videoRate = 0;          // Video bytes sent per second
} stats;

static esp_err_t stream_handler(httpd_req_t *req){
    camera_fb_t * fb = NULL;
    esp_err_t res = ESP_OK;
    char part_buf[64];

    if (!checkToken(req)) return ESP_FAIL;
    res = httpd_resp_set_type(req, _STREAM_CONTENT_TYPE);
    if(res != ESP_OK){
        return res;
    }

    // A boundary before the first frame too: VLC doesn't recognise the stream without it
    res = httpd_resp_send_chunk(req, _STREAM_BOUNDARY, strlen(_STREAM_BOUNDARY));
    int64_t woke = cameraWake();
    while(res == ESP_OK){
        fb = freshFrame(woke); // Always JPEG, see capture_handler()
        if (!fb) {
            Serial.println("Camera capture failed");
            res = ESP_FAIL;
            break;
        }
        size_t hlen = snprintf(part_buf, sizeof(part_buf), _STREAM_PART, fb->len);
        res = httpd_resp_send_chunk(req, part_buf, hlen);
        if(res == ESP_OK){
            res = httpd_resp_send_chunk(req, (const char *)fb->buf, fb->len);
        }
        // Right after the frame: players show a frame once they see the boundary that ends it
        if(res == ESP_OK){
            res = httpd_resp_send_chunk(req, _STREAM_BOUNDARY, strlen(_STREAM_BOUNDARY));
        }
        if(res == ESP_OK){
            framesSent++;
            videoBytes += fb->len;
        }
        esp_camera_fb_return(fb);
        if(res != ESP_OK){
            break;
        }
    }
    cameraDone();
    return res;
}

// Control Handling from Server
// Setup states of motion for Scout
enum state {fwd,rev,stp};
state actstate = stp;
bool motorsRunning = false;
std::mutex motorLock; // Serialises commands (httpd task) with the failsafe (loop task)

// Drive both motors through the MX1508. Values go from -65536 (full reverse) to 65536 (full forward).
// Forward: PWM on the forward pin, reverse pin low.
// Reverse: reverse pin high and inverted PWM on the forward pin, so the drive time is still |value|/65536.
static void setMotors(int left, int right)
{
  ledcWrite(MotorLeftForward, left < 0 ? 65536 + left : left);
  ledcWrite(MotorRightForward, right < 0 ? 65536 + right : right);
  digitalWrite(MotorLeftReverse, left < 0);
  digitalWrite(MotorRightReverse, right < 0);
  motorsRunning = left != 0 || right != 0;
}

// Drive each side at a fraction (-1 to 1) of the current speed.
// Trim is added to the left magnitude and taken from the right, whatever the direction.
// A side with no drive (fraction or speed 0) stays stopped, trim doesn't make it creep.
static int trimmed(double fraction, int trimAmount)
{
  int magnitude = (int)(fabs(fraction) * speed);
  if (magnitude == 0) return 0;
  magnitude = constrain(magnitude + trimAmount, 0, 65536);
  return fraction < 0 ? -magnitude : magnitude;
}

static void drive(double left, double right)
{
  setMotors(trimmed(left, trim), trimmed(right, -trim));
}

// Car commands from the web page: 1 forward, 2 backward, 3 left, 4 right, anything else stops.
// The last one is remembered so speed and trim changes apply while moving.
int carcommand = 5;
static void car(int val);

// Settings the web page can change: the JSON keys of /status, and (except rotation) the ids of the page's controls.
// Saved to flash when they change and restored at boot by loadSettings(), in the "scout32" NVS namespace.
// Uploading the firmware keeps them, uploading with "Erase All Flash" enabled resets them.
static const char* const SettingNames[] = {"speed", "trim", "flash", "quality", "framesize", "rotation",
                                           "brightness", "contrast", "saturation", "mirror"};
static Preferences settings;
static bool settingsOpen = false;
int rotation = 0; // Video rotation in degrees: 0, 90, 180 or 270
static int mirror = 0; // 1 to swap left and right

// The camera's orientation. The sensor can only flip and mirror, which together turn the picture by 180 degrees, so
// it does that part of the rotation, and the page turns the video by the remaining 90 when there is one. Snapshots
// then come out the right way up at 0 and 180. setup() turns on the sensor's flip and mirror as upstream did: that's
// rotation 0. Returns the sensor's result, or -1 without a camera.
static int applyOrientation(sensor_t *s)
{
    if (!s) return -1;
    bool upright = rotation < 180;
    cameraWake(); // Woken for the writes, rather than writing to a stopped sensor
    int res = s->set_vflip(s, upright) | s->set_hmirror(s, upright != (bool)mirror);
    cameraDone();
    return res;
}

// Applies one setting, clamped to its range. val is updated to the clamped value, which is what gets saved.
// Returns 0, or -1 if the variable is unknown or needs the camera and there is none. Call with motorLock held.
static int applySetting(const char *variable, int &val)
{
    sensor_t * s = esp_camera_sensor_get();
    int res = 0;

    if(!strcmp(variable, "framesize")) 
    {
        val = constrain(val, 0, FrameSizeCount - 1);
        if(!s) res = -1; // No camera
        else if(s->pixformat == PIXFORMAT_JPEG) { cameraWake(); res = s->set_framesize(s, FrameSizes[val]); cameraDone(); }
    }
    else if(!strcmp(variable, "quality")) 
    {
      if      (val > 63) val = 63;   // Same range as the web UI slider. Lower is better quality but larger frames.
      else if (val < 10) val = 10;
      if (s) { cameraWake(); res = s->set_quality(s, val); cameraDone(); } // Woken for the write, rather than writing to a powered-down sensor
      else res = -1; // No camera
    }
    else if(!strcmp(variable, "brightness") || !strcmp(variable, "contrast") || !strcmp(variable, "saturation"))
    {
      val = constrain(val, -2, 2); // The sensor's range
      if (!s) res = -1; // No camera
      else {
        cameraWake();
        res = variable[0] == 'b' ? s->set_brightness(s, val) : variable[0] == 'c' ? s->set_contrast(s, val) : s->set_saturation(s, val);
        cameraDone();
      }
    }
    else if(!strcmp(variable, "mirror"))
    {
      val = val ? 1 : 0; // With the rotation, this covers every way the camera can be mounted
      if (s) { mirror = val; res = applyOrientation(s); }
      else res = -1; // No camera
    }
    else if(!strcmp(variable, "flash")) 
    {
      if      (val > 255) val = 255; // 8-bit LED PWM. ledcWrite() takes a uint32_t, so negative values would mean full on.
      else if (val <   0) val = 0;
      lights = val;
      ledcWrite(LEDPIN,lights);
    }
    else if(!strcmp(variable, "speed")) 
    {
      if      (val > 8) val = 8;
      else if (val <   0) val = 0;       
      speed = val * endpoint;
      if (carcommand >= 1 && carcommand <= 4) car(carcommand); // Apply now if moving
    }
    else if(!strcmp(variable, "trim")) 
    {
      if      (val > 1024) val = 1024;
      else if (val < -1024) val = -1024;
      trim = val * 8;
      if (carcommand >= 1 && carcommand <= 4) car(carcommand); // Apply now if moving
    }
    else if(!strcmp(variable, "rotation")) 
    {
      val = (val % 360 + 360) % 360 / 90 * 90; // Whole quarter turns, -90 is 270
      rotation = val;
      applyOrientation(s); // Saved even without a camera, the page still turns the video by 90
    }
    else 
    { 
      Serial.printf("Unknown setting %s\n", variable);
      res = -1; 
    }
    return res;
}

// Opens the settings in flash, the first time it's called. Returns false if they can't be opened.
static bool openSettings()
{
    if (!settingsOpen) {
        settingsOpen = settings.begin("scout32", false);
        if (!settingsOpen) Serial.println("Can't open the settings in flash, using the defaults");
    }
    return settingsOpen;
}

// Saves a setting applied by applySetting(). Only writes when it changed, to spare the flash.
static void saveSetting(const char *variable, int val)
{
    if (settings.getInt(variable, INT32_MIN) != val) settings.putInt(variable, val);
}

// Restores the saved settings. Called once from setup(), after the camera and the LED are set up.
// A setting that was never saved keeps its default: the values at the top of this file, or the camera's from setup().
void loadSettings()
{
    if (!openSettings()) return;
    std::lock_guard<std::mutex> lock(motorLock);
    for (const char *variable : SettingNames) {
        int val = settings.getInt(variable, INT32_MIN); // INT32_MIN: never saved
        if (val == INT32_MIN) continue;
        Serial.printf("Saved setting %s: %d\n", variable, val);
        applySetting(variable, val);
    }
}

// Wi-Fi and page password settings, saved by settings_handler() in the same namespace, as strings.
// A key that was never saved gives the default from the sketch. Forgetting the network saves an empty name,
// which overrides the sketch's default too.
String savedStringSetting(const char *key, const char *fallback)
{
    if (!openSettings() || !settings.isKey(key)) return String(fallback); // isKey(): getString() logs an error if missing
    return settings.getString(key, fallback);
}

static void car(int val)
{
  carcommand = val;
  if (val==1) {
    Serial.println("Forward");
    actstate = fwd; // Set state to modify left & right behavior while moving.
    drive(1, 1);
  }
  else if (val==2) {
    Serial.println("Backward");
    actstate = rev; // Set state to modify left & right behavior while moving.      
    drive(-1, -1);
  }
  else if (val==3) {
    Serial.println("TurnLeft");
    if      (actstate == fwd) { drive(.33, 1); }
    else if (actstate == rev) { drive(-.33, -1); }
    else { drive(-.75, .75); } // Pivot when stopped
  }
  else if (val==4) {
    Serial.println("TurnRight");
    if      (actstate == fwd) { drive(1, .33); }
    else if (actstate == rev) { drive(-1, -.33); }
    else { drive(.75, -.75); } // Pivot when stopped
  }
  else {
    Serial.println("Stop");
    actstate = stp;
    setMotors(0, 0);
  } 
}

// Bluetooth controllers drive with the same commands as the page, from their D-pad or left stick (gamepad.cpp).
// Up or down drives, left or right turns while driving, or pivots on its own. Opposite directions cancel out.
// While a controller holds a direction, the failsafe leaves it alone: the controller stops the Scout when it lets go
// or disconnects. A command from the page takes over. Ignored during a firmware update.
bool controllerDriving = false;
static bool updating = false; // A firmware update is being written, under motorLock

void controllerDrive(bool up, bool down, bool left, bool right)
{
    std::lock_guard<std::mutex> lock(motorLock);
    if (updating) return;
    bool moving = up != down, turning = left != right;
    if (!moving && !turning) {
        if (controllerDriving) car(5); // Leave the page's command alone
        controllerDriving = false;
        return;
    }
    controllerDriving = true;
    heartbeat = millis();
    if (moving) car(up ? 1 : 2); // Sets the state the turn below uses
    else actstate = stp;         // So the turn pivots
    if (turning) car(left ? 3 : 4);
}

void controllerDisconnected()
{
    std::lock_guard<std::mutex> lock(motorLock);
    if (controllerDriving) car(5);
    controllerDriving = false;
}

// The page sends its drive commands over a WebSocket, /ws, so they arrive in order. Its first message is
// "token <token>" (this server doesn't let the handshake be checked), then "car <command>", and "ping" every 2 seconds,
// ignored, so that it notices when the Wi-Fi dropped. Until it's open the
// page sends them to /control like the settings. If the page that last drove closes its WebSocket while the
// Scout moves (reloaded, tab closed), the Scout stops straight away instead of waiting for the failsafe.
// A WebSocket with the right token gets a session context, which identifies it. The server frees it when the
// connection closes.
static void *pageDriver = NULL; // The WebSocket the last drive command came from, NULL if none or HTTP. Under motorLock.

// A drive command from the page, from a WebSocket or HTTP (driver NULL). Call with motorLock held.
static void pageCar(int val, void *driver)
{
    heartbeat = millis();
    controllerDriving = false;
    pageDriver = driver;
    car(val);
}

static void pageSocketClosed(void *ctx)
{
    {
        std::lock_guard<std::mutex> lock(motorLock);
        if (pageDriver == ctx) {
            pageDriver = NULL;
            if (!controllerDriving && (motorsRunning || actstate != stp)) {
                Serial.println("The page driving the Scout closed, stopping");
                car(5);
            }
        }
    }
    free(ctx);
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) return ESP_OK; // The handshake, which this server answers without calling it
    httpd_ws_frame_t frame = {};
    if (httpd_ws_recv_frame(req, &frame, 0) != ESP_OK) return ESP_FAIL; // Its length
    char text[48] = {0,};
    if (frame.len >= sizeof(text)) return ESP_FAIL; // Not from the page: returning an error closes it
    frame.payload = (uint8_t *)text;
    if (httpd_ws_recv_frame(req, &frame, sizeof(text) - 1) != ESP_OK) return ESP_FAIL;
    if (frame.type != HTTPD_WS_TYPE_TEXT) return ESP_OK; // Ignored
    if (!req->sess_ctx) { // The first message: the token, or it's closed
        if (strncmp(text, "token ", 6) || !isToken(text + 6)) return ESP_FAIL;
        req->sess_ctx = malloc(1);
        req->free_ctx = pageSocketClosed;
        return req->sess_ctx ? ESP_OK : ESP_FAIL;
    }
    if (strncmp(text, "car ", 4)) return ESP_OK; // Ignored
    std::lock_guard<std::mutex> lock(motorLock);
    pageCar(atoi(text + 4), req->sess_ctx);
    return ESP_OK;
}

static esp_err_t cmd_handler(httpd_req_t *req)
{
    if (!checkToken(req)) return ESP_FAIL;
    char*  buf;
    size_t buf_len;
    char variable[32] = {0,};
    char value[32] = {0,};

    buf_len = httpd_req_get_url_query_len(req) + 1;
    if (buf_len > 1) {
        buf = (char*)malloc(buf_len);
        if(!buf){
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
        if (httpd_req_get_url_query_str(req, buf, buf_len) == ESP_OK) {
            if (httpd_query_key_value(buf, "var", variable, sizeof(variable)) == ESP_OK &&
                httpd_query_key_value(buf, "val", value, sizeof(value)) == ESP_OK) {
            } else {
                free(buf);
                httpd_resp_send_404(req);
                return ESP_FAIL;
            }
        } else {
            free(buf);
            httpd_resp_send_404(req);
            return ESP_FAIL;
        }
        free(buf);
    } else {
        httpd_resp_send_404(req);
        return ESP_FAIL;
    }

    int val = atoi(value);
    int res = 0;
    bool isCar = !strcmp(variable, "car");

    // Bluetooth controllers: 1 pairs one (for 60 seconds), 0 forgets them all. Not a setting.
    if (!strcmp(variable, "controller")) {
        if (!(val ? pairController() : forgetControllers())) return httpd_resp_send_500(req); // Bluetooth not running, or not built in
        return httpd_resp_send(req, NULL, 0);
    }

    motorLock.lock(); // No return until the unlock below. Not held while sending the response.
    if (isCar) pageCar(val, NULL);
    else {
        heartbeat = millis();
        res = applySetting(variable, val);
    }
    motorLock.unlock();

    if(res){ return httpd_resp_send_500(req); }
    if (!isCar) saveSetting(variable, val); // Outside the lock, as writing to flash can take a while

    return httpd_resp_send(req, NULL, 0);
}

// Writes s as a quoted JSON string, escaping quotes, backslashes and control characters. Returns the length written,
// at most 6 * strlen(s) + 2 (for a network name, 32 bytes at most: 194).
static int jsonString(char *out, const char *s)
{
    char *p = out;
    *p++ = '"';
    for (; *s; s++) {
        unsigned char c = *s;
        if (c == '"' || c == '\\') { *p++ = '\\'; *p++ = c; }
        else if (c < 0x20) p += sprintf(p, "\\u%04x", c);
        else *p++ = c;
    }
    *p++ = '"';
    return p - out;
}

// Decodes a form value (application/x-www-form-urlencoded: + is a space, %XX a byte) into out.
// Returns false if it's malformed, contains a NUL, or doesn't fit in out (out_size includes the terminator).
static bool formDecode(const char *in, char *out, size_t out_size)
{
    size_t n = 0;
    while (*in) {
        int c = (unsigned char)*in++;
        if (c == '+') c = ' ';
        else if (c == '%') {
            if (!isxdigit((unsigned char)in[0]) || !isxdigit((unsigned char)in[1])) return false;
            char hex[3] = {in[0], in[1], 0};
            c = strtol(hex, NULL, 16);
            in += 2;
            if (c == 0) return false;
        }
        if (n + 1 >= out_size) return false;
        out[n++] = c;
    }
    out[n] = 0;
    return true;
}

// Looks up key in a form body and decodes its value into out.
// Returns 1 if found, 0 if absent, -1 if malformed or too long for out.
static int formValue(const char *body, const char *key, char *out, size_t out_size)
{
    char raw[200]; // Fits a 64-byte value with every byte %-encoded
    esp_err_t err = httpd_query_key_value(body, key, raw, sizeof(raw));
    if (err == ESP_ERR_NOT_FOUND) return 0;
    if (err != ESP_OK) return -1;
    return formDecode(raw, out, out_size) ? 1 : -1;
}

// Saves a string setting and reads it back to check it was written.
static bool saveString(const char *key, const char *value)
{
    settings.putString(key, value); // Returns the length, 0 for "" whether it worked or not, so check by reading
    return settings.isKey(key) && settings.getString(key, "") == value;
}

static void restartNow(void *){ esp_restart(); }

// Restarts in a second, enough for the response to reach the page. Stops the motors first.
static void restartSoon()
{
    static esp_timer_handle_t timer = NULL;
    {
        std::lock_guard<std::mutex> lock(motorLock);
        car(5);
    }
    esp_timer_create_args_t args = {};
    args.callback = restartNow;
    args.name = "restart";
    if (!timer && esp_timer_create(&args, &timer) != ESP_OK) esp_restart();
    esp_timer_start_once(timer, 1000000); // Fails harmlessly if a restart is already on its way
}

// Firmware updates over Wi-Fi: POST /update?token=... with the firmware (.bin) as the body,
// and the password in the X-OTA-Password header. Upload with tools/ota.py, or from the page.
// The password goes in ota_password.h, next to this file, which git ignores so it stays out of the repo:
//   #define OTA_PASSWORD "a long password"
// Without it, updates over Wi-Fi are disabled.
#if __has_include("ota_password.h")
#include "ota_password.h"
#endif
#ifndef OTA_PASSWORD
#define OTA_PASSWORD ""
#endif
static const char *otaPassword = OTA_PASSWORD;

// A new firmware has to be confirmed, or the bootloader goes back to the previous one at the next restart.
// It's confirmed when the page (or tools/ota.py) loads its status, which shows it can be reached.
// If that doesn't happen within 5 minutes, it restarts into the previous firmware, so an update that
// breaks Wi-Fi or the web server undoes itself. A firmware that crashes before then goes back straight away.
extern "C" bool verifyRollbackLater() { return true; } // Overrides the core's, which confirms it at startup
static bool firmwarePending = false;
static esp_timer_handle_t rollbackTimer = NULL;

static void rollBack(void *)
{
    if (!firmwarePending) return;
    Serial.println("The new firmware wasn't confirmed, going back to the previous one");
    esp_ota_mark_app_invalid_rollback_and_reboot();
}

// Called once from setup(), when everything is running.
void checkNewFirmware()
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY) return;
    firmwarePending = true;
    Serial.printf("New firmware in %s: open the page to keep it, or the previous one comes back in 5 minutes\n", running->label);
    esp_timer_create_args_t args = {};
    args.callback = rollBack;
    args.name = "rollback";
    if (esp_timer_create(&args, &rollbackTimer) == ESP_OK) esp_timer_start_once(rollbackTimer, 5 * 60 * 1000000ULL);
}

static void confirmFirmware()
{
    if (!firmwarePending) return;
    firmwarePending = false;
    if (rollbackTimer) esp_timer_stop(rollbackTimer);
    esp_ota_mark_app_valid_cancel_rollback();
    Serial.println("New firmware confirmed");
}

static esp_err_t update_handler(httpd_req_t *req)
{
    if (!checkToken(req)) return ESP_FAIL;
    // Compare the whole buffers, padded with zeros, so the time taken doesn't depend on where they differ
    char given[65] = {0,};
    char expected[65] = {0,};
    if (httpd_req_get_hdr_value_str(req, "X-OTA-Password", given, sizeof(given)) != ESP_OK) memset(given, 0, sizeof(given));
    strncpy(expected, otaPassword, sizeof(expected) - 1);
    unsigned char diff = 0;
    for (size_t i = 0; i < sizeof(given); i++) diff |= given[i] ^ expected[i];
    if (!otaPassword[0] || strlen(otaPassword) >= sizeof(expected)) {
        return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Updates over Wi-Fi are disabled: put a password (64 characters at most) in ota_password.h, see app_server.cpp");
    }
    if (diff) return httpd_resp_send_err(req, HTTPD_401_UNAUTHORIZED, "Wrong update password");
    if (req->content_len == 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No firmware");
    if (!Update.begin(req->content_len)) { // Checks it fits in the other app partition
        Serial.printf("Firmware update refused: %s\n", Update.errorString());
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, Update.errorString());
    }
    {
        std::lock_guard<std::mutex> lock(motorLock);
        car(5); // Commands wait until the update is over: this server handles one request at a time
        controllerDriving = false;
        updating = true; // And controllers are ignored
    }
    Serial.printf("Updating the firmware, %u bytes\n", (unsigned)req->content_len);

    const char *error = NULL;
    bool connected = true;
    uint8_t *buf = (uint8_t *)malloc(4096); // Not on the server task's small stack
    if (!buf) error = "Out of memory";
    size_t got = 0;
    int timeouts = 0;
    while (!error && got < req->content_len) {
        int r = httpd_req_recv(req, (char *)buf, min((size_t)4096, req->content_len - got));
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 3) continue;
        if (r <= 0) { error = "Upload interrupted"; connected = false; break; }
        timeouts = 0;
        if (Update.write(buf, r) != (size_t)r) error = Update.errorString(); // E.g. not a firmware file
        got += r;
    }
    free(buf);
    if (!error && !Update.end()) error = Update.errorString(); // Checks the image, then boots it next time
    if (error) {
        Serial.printf("Firmware update failed: %s\n", error);
        Update.abort();
        {
            std::lock_guard<std::mutex> lock(motorLock);
            updating = false;
        }
        if (!connected) return ESP_FAIL;
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_send(req, error, HTTPD_RESP_USE_STRLEN);
    }
    Serial.println("Firmware updated, restarting");
    esp_err_t res = httpd_resp_send(req, "Updated, restarting", HTTPD_RESP_USE_STRLEN);
    restartSoon();
    return res;
}

// Page password, asked by the browser (HTTP basic authentication) when it loads the page. Empty: none.
// Only the page needs it: every other request needs the access token, which only the page gives out.
// That also keeps the video working, as browsers don't ask for passwords for images from another port.
static String pagePass;
static const char* BASIC_REALM = "Basic realm=\"Scout32\", charset=\"UTF-8\"";

// Returns true if there's no page password, or the request has it. Any user name is accepted.
// Otherwise sends 401, which makes the browser ask for it, and returns false.
static bool checkPagePassword(httpd_req_t *req)
{
    if (pagePass.length() == 0) return true;
    char header[200];
    unsigned char decoded[150] = {0,}; // user:password
    size_t len = 0;
    bool ok = false;
    if (httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof(header)) == ESP_OK &&
        !strncmp(header, "Basic ", 6) &&
        mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &len, (const unsigned char *)header + 6, strlen(header + 6)) == 0) {
        decoded[len] = 0;
        const char *given = strchr((const char *)decoded, ':');
        if (given) {
            given++;
            // Compare the whole padded buffers, so the time taken doesn't depend on where they differ
            char a[64] = {0,}, b[64] = {0,};
            strncpy(a, given, sizeof(a) - 1);
            strncpy(b, pagePass.c_str(), sizeof(b) - 1);
            unsigned char diff = strlen(given) != pagePass.length();
            for (size_t i = 0; i < sizeof(a); i++) diff |= a[i] ^ b[i];
            ok = !diff;
        }
    }
    if (ok) return true;
    httpd_resp_set_status(req, "401 Unauthorized");
    httpd_resp_set_hdr(req, "WWW-Authenticate", BASIC_REALM);
    httpd_resp_send(req, "Wrong or missing page password", HTTPD_RESP_USE_STRLEN);
    return false;
}

// Passwords set from the page (the Scout's network, the page): empty, or 8 to 63 plain ASCII characters,
// which Wi-Fi needs, and which browsers all send the same way for basic authentication.
static const char* passwordError(const char *pw, const char *tooShort, const char *notPlain)
{
    size_t len = strlen(pw);
    if (len > 0 && len < 8) return tooShort;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)pw[i] < 32 || (unsigned char)pw[i] > 126) return notPlain;
    }
    return NULL;
}

// Settings from the page: POST /settings?token=... with a form body. Only the fields sent are changed:
//   ssid, pass: the network to join at boot (pass is optional). An empty ssid forgets it: the Scout runs its own network.
//   appass: the password of the Scout's own network, empty for an open network.
//   pagepass: the page password, empty for none.
// Wi-Fi changes restart the Scout to apply them, the page password applies straight away.
// Answers 400 with a message the page shows if a value isn't valid.
static esp_err_t settings_handler(httpd_req_t *req)
{
    if (!checkToken(req)) return ESP_FAIL;
    char body[512];
    if (req->content_len == 0 || req->content_len >= sizeof(body)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No settings, or too long");
    }
    size_t got = 0;
    int timeouts = 0; // Give up on a stalled upload, which would block every other request
    while (got < req->content_len) {
        int r = httpd_req_recv(req, body + got, req->content_len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 3) continue;
        if (r <= 0) return ESP_FAIL;
        timeouts = 0;
        got += r;
    }
    body[got] = 0;

    char ssid[33], pass[65], appass[64], pagepass[64]; // Wi-Fi limits: 32-byte network names, 64-character passwords, 63 for an AP
    int hasSsid = formValue(body, "ssid", ssid, sizeof(ssid));
    int hasPass = formValue(body, "pass", pass, sizeof(pass));
    int hasAppass = formValue(body, "appass", appass, sizeof(appass));
    int hasPagepass = formValue(body, "pagepass", pagepass, sizeof(pagepass));
    const char *error = NULL;
    if (hasSsid < 0) error = "The network name can't be longer than 32 bytes";
    else if (hasPass < 0) error = "The network password can't be longer than 64 characters";
    else if (hasAppass < 0) error = "The Scout's password can't be longer than 63 characters";
    else if (hasPagepass < 0) error = "The page password can't be longer than 63 characters";
    else if (hasPass && !hasSsid) error = "A network password needs a network name";
    else if (!hasSsid && !hasAppass && !hasPagepass) error = "No settings";
    if (!error && hasAppass) error = passwordError(appass, "The Scout's password needs at least 8 characters",
                                                   "The Scout's password can only use plain letters, digits, spaces and symbols");
    if (!error && hasPagepass) error = passwordError(pagepass, "The page password needs at least 8 characters",
                                                     "The page password can only use plain letters, digits, spaces and symbols");
    if (error) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, error);

    if (!hasSsid || !ssid[0] || !hasPass) pass[0] = 0; // No password without a network
    bool saved = openSettings();
    if (saved && hasSsid) saved = saveString("wifi_ssid", ssid) && saveString("wifi_pass", pass);
    if (saved && hasAppass) saved = saveString("ap_pass", appass);
    if (saved && hasPagepass) saved = saveString("page_pass", pagepass);
    if (!saved) {
        httpd_resp_set_status(req, "500 Internal Server Error");
        return httpd_resp_send(req, "Couldn't save the settings", HTTPD_RESP_USE_STRLEN);
    }
    if (hasSsid) Serial.printf("Saved Wi-Fi network '%s'\n", ssid);
    if (hasAppass) Serial.printf("Saved the Scout's network password (%s)\n", appass[0] ? "set" : "none");
    if (hasPagepass) {
        pagePass = pagepass;
        Serial.printf("Saved the page password (%s)\n", pagepass[0] ? "set" : "none");
    }
    if (!hasSsid && !hasAppass) return httpd_resp_send(req, "Saved", HTTPD_RESP_USE_STRLEN);
    Serial.println("Restarting to apply the Wi-Fi settings");
    esp_err_t res = httpd_resp_send(req, "Saved, restarting", HTTPD_RESP_USE_STRLEN);
    restartSoon();
    return res;
}

// Why the Scout last started, for the page's Status section. The brownout detector is off (see setup()),
// so a sagging supply restarts it as "power on".
static const char *resetReason()
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart"; // Firmware update, Wi-Fi change
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_EXT: return "reset pin";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    default: return "other";
    }
}

static esp_err_t status_handler(httpd_req_t *req){
    if (!checkToken(req)) return ESP_FAIL;
    confirmFirmware(); // The page could load: keep a new firmware
    static char json_response[1536]; // At most about 1300 bytes: 2 controller names and a network name of control characters

    sensor_t * s = esp_camera_sensor_get();
    char * p = json_response;
    *p++ = '{';

    p+=sprintf(p, "\"camera\":%d,", s ? 1 : 0); // The page shows a message instead of the video when 0
    if (s) { // NULL if the camera failed to initialise
      int framesize = 0; // Report the slider position, not the framesize_t value
      for (int i = 0; i < FrameSizeCount; i++) {
        if (FrameSizes[i] == s->status.framesize) framesize = i;
      }
      p+=sprintf(p, "\"framesize\":%d,", framesize);
      p+=sprintf(p, "\"quality\":%u,", s->status.quality);
      p+=sprintf(p, "\"brightness\":%d,\"contrast\":%d,\"saturation\":%d,", s->status.brightness, s->status.contrast,
                 s->status.saturation);
      p+=sprintf(p, "\"mirror\":%d,", mirror);
    }
    p+=sprintf(p, "\"speed\":%d,", speed / endpoint);
    p+=sprintf(p, "\"trim\":%d,", trim / 8);
    p+=sprintf(p, "\"rotation\":%d,", rotation);
    // Wi-Fi: "ssid" fills the page's network field. Passwords are never sent back, only whether the AP has one.
    p+=sprintf(p, "\"wifi\":\"%s\",", (WiFi.getMode() & WIFI_MODE_STA) ? "home" : wifiFallback ? "fallback" : "ap");
    p+=sprintf(p, "\"ssid\":"); p+=jsonString(p, wifiHome.c_str()); *p++ = ',';
    p+=sprintf(p, "\"apName\":"); p+=jsonString(p, apName); *p++ = ',';
    p+=sprintf(p, "\"hostname\":"); p+=jsonString(p, hostname); *p++ = ',';
    p+=sprintf(p, "\"appassSet\":%d,", savedStringSetting("ap_pass", apPassword).length() > 0);
    p+=sprintf(p, "\"pagepassSet\":%d,", pagePass.length() > 0);
    // Identifies the build, tools/ota.py checks the update is running. The start of the ELF's SHA-256, read directly:
    // esp_app_get_elf_sha256() stops at 9 characters (CONFIG_APP_RETRIEVE_LEN_ELF_SHA).
    const uint8_t *elf = esp_app_get_description()->app_elf_sha256;
    p+=sprintf(p, "\"firmware\":\"");
    for (int i = 0; i < 8; i++) p+=sprintf(p, "%02x", elf[i]);
    p+=sprintf(p, "\",");
    // Health, for the page's Status section: seconds since boot and why it started, internal memory (what Wi-Fi and
    // Bluetooth need) free now, at its lowest since boot and as the largest block, free PSRAM, the Wi-Fi signal
    // in dBm when joined to a network, the live stats above, what drives the motors and the failsafe stops since boot.
    p+=sprintf(p, "\"uptime\":%lu,\"reset\":\"%s\",", (unsigned long)(millis() / 1000), resetReason());
    p+=sprintf(p, "\"heap\":%lu,\"heapMin\":%lu,\"heapBlock\":%lu,", (unsigned long)ESP.getFreeHeap(),
               (unsigned long)ESP.getMinFreeHeap(), (unsigned long)ESP.getMaxAllocHeap());
    if (psramFound()) p+=sprintf(p, "\"psram\":%lu,", (unsigned long)ESP.getFreePsram());
    if ((WiFi.getMode() & WIFI_MODE_STA) && WiFi.isConnected()) p+=sprintf(p, "\"rssi\":%d,", (int)WiFi.RSSI());
    // The Wi-Fi channel, and the devices on the Scout's own network when it runs one
    p+=sprintf(p, "\"channel\":%d,", (int)WiFi.channel());
    if (WiFi.getMode() & WIFI_MODE_AP) p+=sprintf(p, "\"clients\":%d,", (int)WiFi.softAPgetStationNum());
    {
        std::lock_guard<std::mutex> lock(statsLock);
        if (!isnan(stats.temp)) p+=sprintf(p, "\"temp\":%.1f,\"tempMax\":%.1f,", stats.temp, stats.tempMax);
        p+=sprintf(p, "\"cpu\":[%d,%d],\"fps\":%.1f,\"video\":%lu,", stats.cpu[0], stats.cpu[1], stats.fps,
                   (unsigned long)stats.videoRate);
    }
    {
        std::lock_guard<std::mutex> lock(motorLock);
        p+=sprintf(p, "\"driving\":\"%s\",\"stops\":%u,", !motorsRunning ? "stopped" : controllerDriving ? "controller" : "page",
                   failsafeStops);
    }
    // Bluetooth controllers, if built in: the connected ones' names and signals in dB below the good range (0:
    // good, left out until measured, and for Bluetooth LE), and the seconds left to pair one (0: not pairing)
    if (ControllersBuiltIn) {
        p+=sprintf(p, "\"controllers\":[");
        char name[48];
        int signal;
        bool first = true;
        for (int i = 0; controllerName(i, name, sizeof(name), &signal); i++) {
            if (!name[0]) continue;
            if (!first) *p++ = ',';
            first = false;
            p+=sprintf(p, "{\"name\":"); p+=jsonString(p, name);
            if (signal != 127) p+=sprintf(p, ",\"rssi\":%d", signal);
            *p++ = '}';
        }
        p+=sprintf(p, "],\"pairing\":%d,", pairingLeft());
    }
    p+=sprintf(p, "\"flash\":%d", lights);
    *p++ = '}';
    *p++ = 0;
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json_response, strlen(json_response));
}

// Front End / GUI Webpage: the files in web/ (repo root), packed into web_files.h by tools/pack_web.py
#include "web_files.h"

static const WebFile* findWebFile(const char *path, size_t len){
    for (size_t i = 0; i < WebFileCount; i++) {
        if (strlen(WebFiles[i].path) == len && !strncmp(WebFiles[i].path, path, len)) return &WebFiles[i];
    }
    return NULL;
}

// The page, with the access token filled in. Never cached, as a cached page would carry an old token.
static esp_err_t index_handler(httpd_req_t *req){
    if (!checkPagePassword(req)) return ESP_OK; // 401 sent
    const WebFile *f = findWebFile("/index.html", strlen("/index.html"));
    if (!f) return httpd_resp_send_404(req);
    const char *page = (const char *)f->data;
    httpd_resp_set_type(req, f->type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    // Send the page in three chunks: up to the marker, the token, then the rest.
    // The data isn't NUL-terminated, so search within its length.
    size_t mlen = strlen(TOKEN_MARKER);
    size_t at = 0;
    while (at + mlen <= f->len && memcmp(page + at, TOKEN_MARKER, mlen)) at++;
    if (at + mlen > f->len) return httpd_resp_send(req, page, f->len); // No marker
    if (httpd_resp_send_chunk(req, page, at) != ESP_OK ||
        httpd_resp_send_chunk(req, token, strlen(token)) != ESP_OK ||
        httpd_resp_send_chunk(req, page + at + mlen, f->len - at - mlen) != ESP_OK) {
        return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

// The other files in web/ (style.css, app.js, images). No token needed, they hold nothing private.
// The browser keeps them cached and revalidates with the ETag, so after the first load they cost a 304.
static esp_err_t file_handler(httpd_req_t *req){
    size_t len = strcspn(req->uri, "?"); // Path only
    if (len == strlen("/index.html") && !strncmp(req->uri, "/index.html", len)) return index_handler(req);
    const WebFile *f = findWebFile(req->uri, len);
    if (!f) return httpd_resp_send_404(req);
    httpd_resp_set_hdr(req, "ETag", f->etag);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache"); // Cache, but check it's still current
    char tag[40];
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", tag, sizeof(tag)) == ESP_OK && !strcmp(tag, f->etag)) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }
    httpd_resp_set_type(req, f->type);
    return httpd_resp_send(req, (const char *)f->data, f->len);
}

// The page asks for the video at /stream on its own address, so a reverse proxy can send that path to port 81 and
// the video comes through the proxy like the page. Without a proxy, the request lands here, on port 80: send the
// browser to port 81 of the address it used. The stream server checks the token.
static esp_err_t stream_redirect_handler(httpd_req_t *req){
    char host[64], query[128] = "", location[220];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK) return httpd_resp_send_404(req);
    char *port = strchr(host, ':');
    if (port) *port = 0;
    httpd_req_get_url_query_str(req, query, sizeof(query));
    snprintf(location, sizeof(location), "http://%s:81/stream?%s", host, query);
    httpd_resp_set_status(req, "307 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", location);
    return httpd_resp_send(req, NULL, 0);
}

// Finally, if all is well with the camera, encoding, and all else, here it is, the actual camera server.
// If it works, use your new camera robot to grab a beer from the fridge using function Request.Fridge("beer","buschlite")
void startCameraServer()
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Browsers keep connections open, and phones can leave them hanging. Once all 7 are taken, close the one
    // unused for longest instead of refusing new ones, which would lock the page out.
    config.lru_purge_enable = true;
    config.max_uri_handlers = 9; // The 8 by default are all taken on port 80

    // New access token. Wi-Fi is up by now, so esp_fill_random() gives true random numbers.
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    for (int i = 0; i < 16; i++) sprintf(token + 2 * i, "%02x", bytes[i]);
    Serial.printf("Access token: %s\n", token); // For using /stream or /capture directly
    pagePass = savedStringSetting("page_pass", pagePassword);
    if (pagePass.length() > 0) Serial.println("The page asks for a password");

    httpd_uri_t index_uri = {
        .uri       = "/",
        .method    = HTTP_GET,
        .handler   = index_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t status_uri = {
        .uri       = "/status",
        .method    = HTTP_GET,
        .handler   = status_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t cmd_uri = {
        .uri       = "/control",
        .method    = HTTP_GET,
        .handler   = cmd_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t capture_uri = {
        .uri       = "/capture",
        .method    = HTTP_GET,
        .handler   = capture_handler,
        .user_ctx  = NULL
    };

    // Registered last: handlers are tried in order, so it only gets what the others don't match
    httpd_uri_t file_uri = {
        .uri       = "/*",
        .method    = HTTP_GET,
        .handler   = file_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t ws_uri = {};
    ws_uri.uri = "/ws";
    ws_uri.method = HTTP_GET;
    ws_uri.handler = ws_handler;
    ws_uri.is_websocket = true;

    httpd_uri_t update_uri = {
        .uri       = "/update",
        .method    = HTTP_POST,
        .handler   = update_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t settings_uri = {
        .uri       = "/settings",
        .method    = HTTP_POST,
        .handler   = settings_handler,
        .user_ctx  = NULL
    };

   httpd_uri_t stream_uri = {
        .uri       = "/stream",
        .method    = HTTP_GET,
        .handler   = stream_handler,
        .user_ctx  = NULL
    };

    httpd_uri_t stream_redirect_uri = {
        .uri       = "/stream",
        .method    = HTTP_GET,
        .handler   = stream_redirect_handler,
        .user_ctx  = NULL
    };
    
    Serial.printf("Starting web server on port: '%d'\n", config.server_port);
    config.uri_match_fn = httpd_uri_match_wildcard; // For file_uri's "/*"
    if (httpd_start(&camera_httpd, &config) == ESP_OK) {
        httpd_register_uri_handler(camera_httpd, &index_uri);
        httpd_register_uri_handler(camera_httpd, &cmd_uri);
        httpd_register_uri_handler(camera_httpd, &status_uri);
        httpd_register_uri_handler(camera_httpd, &capture_uri);
        httpd_register_uri_handler(camera_httpd, &settings_uri);
        httpd_register_uri_handler(camera_httpd, &update_uri);
        httpd_register_uri_handler(camera_httpd, &ws_uri);
        httpd_register_uri_handler(camera_httpd, &stream_redirect_uri);
        httpd_register_uri_handler(camera_httpd, &file_uri);
    }
    config.uri_match_fn = NULL; // The stream server matches exactly

    config.server_port += 1;
    config.ctrl_port += 1;
    Serial.printf("Starting stream server on port: '%d'\n", config.server_port);
    if (httpd_start(&stream_httpd, &config) == ESP_OK) {
        httpd_register_uri_handler(stream_httpd, &stream_uri);
    }
}

// Failsafe, called from loop(): stop if no command was received within the last 4 seconds.
// Only acts (and logs) once, when the Scout isn't already stopped.
void checkFailsafe()
{
    std::lock_guard<std::mutex> lock(motorLock);
    unsigned long silence = millis() - heartbeat; // Unsigned, so millis() wrapping around is fine
    if (silence > 4000 && !controllerDriving && (motorsRunning || actstate != stp)) {
        Serial.printf("Stopping. Disconnected for: '%lu'ms\n", silence); // Notify and stop motors if no signal.
        car(5); // Also forgets the last command, so a later speed or trim change doesn't restart the motors
        failsafeStops++;
    }
}

// Live stats, called from loop(): updates them once a second. The core loads come from the time each core's idle
// task ran, which FreeRTOS counts in microseconds of esp_timer. The temperature sensor of the original ESP32 is rough:
// a few degrees off, differently on each chip, so it's for watching trends.
void sampleStats()
{
    static bool started = false;
    static uint32_t lastTime, lastIdle[2], lastFrames, lastBytes;
    uint32_t now = (uint32_t)esp_timer_get_time(); // Wraps around after 71 minutes, like the idle counters
    if (started && now - lastTime < 1000000) return;
    uint32_t idle[2] = {(uint32_t)ulTaskGetIdleRunTimeCounterForCore(0), (uint32_t)ulTaskGetIdleRunTimeCounterForCore(1)};
    uint32_t frames = framesSent, bytes = videoBytes;
    float temp = temperatureRead();
    std::lock_guard<std::mutex> lock(statsLock);
    stats.temp = temp;
    if (isnan(stats.tempMax) || temp > stats.tempMax) stats.tempMax = temp;
    if (started) {
        uint32_t elapsed = now - lastTime;
        for (int core = 0; core < 2; core++) {
            uint32_t idleTime = idle[core] - lastIdle[core];
            stats.cpu[core] = idleTime >= elapsed ? 0 : (int)(100 - (uint64_t)idleTime * 100 / elapsed);
        }
        stats.fps = (frames - lastFrames) * 1e6f / elapsed;
        stats.videoRate = (uint64_t)(bytes - lastBytes) * 1000000 / elapsed;
    }
    started = true;
    lastTime = now;
    lastIdle[0] = idle[0];
    lastIdle[1] = idle[1];
    lastFrames = frames;
    lastBytes = bytes;
}
