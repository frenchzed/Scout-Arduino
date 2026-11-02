// Import Motor Definitions from ino
extern const int MotorLeftForward; // LF GPIO Pin
extern const int MotorRightForward; // RF GPIO Pin
extern const int MotorLeftReverse; // LR GPIO Pin
extern const int MotorRightReverse; // RR GPIO Pin
extern const int LEDPIN; // LED GPIO Pin

// Define PWM Values - You shouldn't need to touch this.
int endpoint = 8000;
int speed = 8 * endpoint;
int trim = 0;
int lights = 10; // Headlight brightness (0-255), also used by setup() after the ready blink
unsigned long heartbeat = 0; // millis() of the last command, for the failsafe

// Libraries. Updated for ESP32 Arduino core 3.x
#include <esp32-hal-ledc.h> 
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_camera.h"
#include "img_converters.h"
#include "Arduino.h"
#include <mutex>
#include "esp_random.h"
#include <Preferences.h>

// Resolution slider positions 0-6, as in upstream v2.3 on core 1.0.6.
// Mapped by name because core 3.x inserted sizes (128X128, 320X320) into framesize_t, shifting the numbers.
// The camera is initialised at the last (largest) entry so its buffers fit every choice, see setup().
static const framesize_t FrameSizes[] = {
  FRAMESIZE_96X96, FRAMESIZE_QQVGA, FRAMESIZE_QCIF, FRAMESIZE_HQVGA, FRAMESIZE_240X240, FRAMESIZE_QVGA, FRAMESIZE_CIF
};
static const int FrameSizeCount = sizeof(FrameSizes) / sizeof(FrameSizes[0]);

// Stream Encoding
typedef struct {
        httpd_req_t *req;
        size_t len;
} jpg_chunking_t;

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

// Sends 403 and returns false unless the request's query has token=<token>.
static bool checkToken(httpd_req_t *req){
    char query[128];
    char given[sizeof(token)] = {0,};
    size_t len = httpd_req_get_url_query_len(req);
    if (len == 0 || len >= sizeof(query) ||
        httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "token", given, sizeof(given)) != ESP_OK) { // Also fails if too long
        memset(given, 0, sizeof(given));
    }
    unsigned char diff = 0;
    for (size_t i = 0; i < sizeof(token); i++) diff |= given[i] ^ token[i]; // Includes the terminator, so length counts
    if (diff || !token[0]) {
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Missing or old token, reload the page");
        return false;
    }
    return true;
}

static size_t jpg_encode_stream(void * arg, size_t index, const void* data, size_t len){
    jpg_chunking_t *j = (jpg_chunking_t *)arg;
    if(!index){
        j->len = 0;
    }
    if(httpd_resp_send_chunk(j->req, (const char *)data, len) != ESP_OK){
        return 0;
    }
    j->len += len;
    return len;
}

static esp_err_t capture_handler(httpd_req_t *req){
    if (!checkToken(req)) return ESP_FAIL;
    camera_fb_t * fb = NULL;
    esp_err_t res = ESP_OK;

    fb = esp_camera_fb_get();
    if (!fb) {
        Serial.println("Camera capture failed");
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_set_hdr(req, "Content-Disposition", "inline; filename=capture.jpg");

    if(fb->format == PIXFORMAT_JPEG){
        res = httpd_resp_send(req, (const char *)fb->buf, fb->len);
    } else {
        jpg_chunking_t jchunk = {req, 0};
        res = frame2jpg_cb(fb, 80, jpg_encode_stream, &jchunk)?ESP_OK:ESP_FAIL;
        httpd_resp_send_chunk(req, NULL, 0);
    }
    esp_camera_fb_return(fb);
    return res;
}

static esp_err_t stream_handler(httpd_req_t *req){
    camera_fb_t * fb = NULL;
    esp_err_t res = ESP_OK;
    size_t _jpg_buf_len = 0;
    uint8_t * _jpg_buf = NULL;
    char part_buf[64];

    if (!checkToken(req)) return ESP_FAIL;
    res = httpd_resp_set_type(req, _STREAM_CONTENT_TYPE);
    if(res != ESP_OK){
        return res;
    }

    while(true){
        fb = esp_camera_fb_get();
        if (!fb) {
            Serial.println("Camera capture failed");
            res = ESP_FAIL;
        } else {
             {
                if(fb->format != PIXFORMAT_JPEG){
                    bool jpeg_converted = frame2jpg(fb, 80, &_jpg_buf, &_jpg_buf_len);
                    esp_camera_fb_return(fb);
                    fb = NULL;
                    if(!jpeg_converted){
                        Serial.println("JPEG compression failed");
                        res = ESP_FAIL;
                    }
                } else {
                    _jpg_buf_len = fb->len;
                    _jpg_buf = fb->buf;
                }
            }
        }
        if(res == ESP_OK){
            size_t hlen = snprintf(part_buf, sizeof(part_buf), _STREAM_PART, _jpg_buf_len);
            res = httpd_resp_send_chunk(req, part_buf, hlen);
        }
        if(res == ESP_OK){
            res = httpd_resp_send_chunk(req, (const char *)_jpg_buf, _jpg_buf_len);
        }
        if(res == ESP_OK){
            res = httpd_resp_send_chunk(req, _STREAM_BOUNDARY, strlen(_STREAM_BOUNDARY));
        }
        if(fb){
            esp_camera_fb_return(fb);
            fb = NULL;
            _jpg_buf = NULL;
        } else if(_jpg_buf){
            free(_jpg_buf);
            _jpg_buf = NULL;
        }
        if(res != ESP_OK){
            break;
        }
    }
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

// Settings the web page can change: the JSON keys of /status, and (except rotation) the slider ids.
// Saved to flash when they change and restored at boot by loadSettings(), in the "scout32" NVS namespace.
// Uploading the firmware keeps them, uploading with "Erase All Flash" enabled resets them.
static const char* const SettingNames[] = {"speed", "trim", "flash", "quality", "framesize", "rotation"};
static Preferences settings;
int rotation = 0; // Video rotation in degrees: 0, 90, 180 or 270. Only the page uses it, to rotate the image.

// Applies one setting, clamped to its range. val is updated to the clamped value, which is what gets saved.
// Returns 0, or -1 if the variable is unknown or needs the camera and there is none. Call with motorLock held.
static int applySetting(const char *variable, int &val)
{
    sensor_t * s = esp_camera_sensor_get();
    int res = 0;

    if(!strcmp(variable, "framesize")) 
    {
        Serial.println("framesize");
        val = constrain(val, 0, FrameSizeCount - 1);
        if(!s) res = -1; // No camera
        else if(s->pixformat == PIXFORMAT_JPEG) res = s->set_framesize(s, FrameSizes[val]);
    }
    else if(!strcmp(variable, "quality")) 
    {
      Serial.println("quality");
      if      (val > 63) val = 63;   // Same range as the web UI slider. Lower is better quality but larger frames.
      else if (val < 10) val = 10;
      res = s ? s->set_quality(s, val) : -1; // -1: no camera
    }
    //Remote Control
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
    }
    else 
    { 
      Serial.println("variable");
      res = -1; 
    }
    return res;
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
    if (!settings.begin("scout32", false)) {
        Serial.println("Can't open the settings in flash, using the defaults");
        return;
    }
    std::lock_guard<std::mutex> lock(motorLock);
    for (const char *variable : SettingNames) {
        int val = settings.getInt(variable, INT32_MIN); // INT32_MIN: never saved
        if (val == INT32_MIN) continue;
        Serial.printf("Saved setting %s: %d\n", variable, val);
        applySetting(variable, val);
    }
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

    motorLock.lock(); // No return until the unlock below. Not held while sending the response.
    heartbeat = millis();
    if (isCar) car(val);
    else res = applySetting(variable, val);
    motorLock.unlock();

    if(res){ return httpd_resp_send_500(req); }
    if (!isCar) saveSetting(variable, val); // Outside the lock, as writing to flash can take a while

    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t status_handler(httpd_req_t *req){
    if (!checkToken(req)) return ESP_FAIL;
    static char json_response[1024];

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
    }
    p+=sprintf(p, "\"speed\":%d,", speed / endpoint);
    p+=sprintf(p, "\"trim\":%d,", trim / 8);
    p+=sprintf(p, "\"rotation\":%d,", rotation);
    p+=sprintf(p, "\"flash\":%d", lights);
    *p++ = '}';
    *p++ = 0;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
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

// Finally, if all is well with the camera, encoding, and all else, here it is, the actual camera server.
// If it works, use your new camera robot to grab a beer from the fridge using function Request.Fridge("beer","buschlite")
void startCameraServer()
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();

    // New access token. Wi-Fi is up by now, so esp_fill_random() gives true random numbers.
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    for (int i = 0; i < 16; i++) sprintf(token + 2 * i, "%02x", bytes[i]);
    Serial.printf("Access token: %s\n", token); // For using /stream or /capture directly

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

   httpd_uri_t stream_uri = {
        .uri       = "/stream",
        .method    = HTTP_GET,
        .handler   = stream_handler,
        .user_ctx  = NULL
    };
    
    Serial.printf("Starting web server on port: '%d'\n", config.server_port);
    config.uri_match_fn = httpd_uri_match_wildcard; // For file_uri's "/*"
    if (httpd_start(&camera_httpd, &config) == ESP_OK) {
        httpd_register_uri_handler(camera_httpd, &index_uri);
        httpd_register_uri_handler(camera_httpd, &cmd_uri);
        httpd_register_uri_handler(camera_httpd, &status_uri);
        httpd_register_uri_handler(camera_httpd, &capture_uri);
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
    if (silence > 4000 && (motorsRunning || actstate != stp)) {
        Serial.printf("Stopping. Disconnected for: '%lu'ms\n", silence); // Notify and stop motors if no signal.
        car(5); // Also forgets the last command, so a later speed or trim change doesn't restart the motors
    }
}
