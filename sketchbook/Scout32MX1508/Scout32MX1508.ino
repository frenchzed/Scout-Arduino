   /*
Pilot Hobbies Scout32 - For ESP32
Version 2.x (TBD) - Requires ESP32 Arduino core 3.x (tested with 3.3.12)

I recommend this new motor driver variation over the older ESC / Modified Servo code.
The motor driver approach is cheaper and less prone to drift and calibration errors.
Version 2.2 is still included for use with Servos and ESCs.

DRV8833 pinout (motors.cpp):
GPIO12 - IN1 - Left FWD
GPIO13 - IN2 - Left REV
GPIO15 - IN3 - Right FWD
GPIO14 - IN4 - Right REV
GPIO2  - EEP - Optional driver sleep: only with the module's J1 bridge cut and a resistor to ground (see the README)

Updates since 2.2
- Uses 2 less PWM channels, freeing up channels for servos and such.
- Replaced hard coded PWM / GPIO numbers with named variables for easy redefinitions.

Updates since 2.3
- Ported to ESP32 Arduino core 3.x (no longer compiles with 1.0.6).
- New LEDC API: ledcAttachChannel() / ledcWrite() by pin.
- Motor PWM at 1000 Hz (16-bit cannot do 8000 Hz; 1.0.6 silently ran at ~1220 Hz). Now 20 kHz, see below.
- Camera config zero-initialised, uses grab_mode / fb_location, dropped dl_lib dependency.
- Resolution slider mapped to frame sizes by name, as core 3.x renumbered them. Camera starts at CIF so buffers fit.
- Motor control centralised in setMotors().
- Requests need an access token, random on every boot, so other web sites can't drive the Scout.
- Web page moved to web/ (repo root) as plain files, packed into web_files.h by tools/pack_web.py.
- Speed, trim, lights, quality, resolution and rotation are saved on the Scout (NVS) and restored at boot.
- Wi-Fi set up from the web page: join a network at boot, falling back to the Scout's own network (with an optional
  password) if it can't. Replaces the ap / ssid / password settings. Never waits forever, doesn't print passwords.
- Optional page password (HTTP basic authentication), off by default, set from the page.
- Hostname set before the Wi-Fi starts, as core 3.x only applies it then (upstream's was ignored).
- Firmware updates over Wi-Fi (POST /update, password in ota_password.h), with two app partitions (partitions.csv).
  A new firmware that isn't confirmed by loading the page within 5 minutes is rolled back.
- Optional Bluetooth game controllers (gamepad.cpp, off by default): paired from the page, they drive with the D-pad
  or the left stick. Needs the library made by tools/bluepad32/make_library.py.
- Status section on the web page: chip temperature, CPU load, memory, Wi-Fi signal, video rate, the restart reason
  and failsafe stops, live with graphs. sampleStats() measures them once a second.
- The controllers' Bluetooth signal, on the page with the stats.
- The page drives over a WebSocket (/ws): commands in order, and a stop as soon as the driving page closes.
- The CPU runs at 80 MHz instead of 240, to save power.
- Leftovers removed: CORS headers (the page is served by the Scout itself), stale comments and debug prints.
- Camera clock at 24 MHz instead of 20, whose harmonics fall on Wi-Fi channels and stalled the Wi-Fi.
- Controllers: Bluetooth Classic only, and smaller task stacks, to leave memory for Wi-Fi with the camera on.
- The page asks for the video at /stream on its own address, redirected to port 81, so a reverse proxy can serve it.
- Memory requests of 64 bytes and more go to PSRAM, leaving more internal memory to Wi-Fi.
- No conversion of non-JPEG frames (the camera always sends JPEG), which frees 8 KB of internal memory.
- Controllers: one connected at a time instead of two, which frees 5.6 KB of internal memory.
- The camera sleeps (its clock stopped) when nobody has watched for 10 seconds, to save power.
- The page stops the video while it's hidden, so the camera can sleep.
- The headlight is off by default instead of dimly lit, to save power.
- Picture settings on the page: brightness, contrast, saturation and mirror, saved with the others.
- The camera turns the picture by 180 degrees itself, so snapshots come out the right way up too.
- Page redesigned for phones: dark, video first, a layout for holding the phone sideways, touch buttons that
  don't select text or open menus, and the camera settings together in the Picture section.
- The Quality slider is sharper to the right, it was the other way round.
- Full screen button for the video and the driving buttons.
- The page can be saved to a phone's home screen, with an icon, and opens full screen from there.
- The video stream plays in VLC: it starts with a boundary, before the first frame.
- Joins the strongest access point of the network, not the first one found.
- The page restarts the video after the Wi-Fi drops.
- Moves to a stronger access point of the network when the signal gets weak.
- The motor pins are set up first at boot, before the camera, instead of after it.
- Drives a DRV8833 instead of an MX1508 (motors.cpp): PWM at 20 kHz instead of 1 kHz, on both inputs, so both
  directions drive the same way. With its optional sleep pin wired, the driver sleeps until the firmware has set its
  inputs, and before a restart.
- The motors' voltage is capped (MotorMaxPercent), so motors rated below the battery's voltage don't overheat.
  It can also be set in local_config.h (MOTOR_MAX_PERCENT), for a build of your own.
- The four motor pins go low together at boot. One at a time, a motor drove for about 130 us between its two pins.
- A crash or a brownout stops the motors at once. They kept driving through the restart, about 1.4 s after a crash.
- Speed changes ramp, from stopped to full in 0.3 s, so the motors don't draw their stall current.
- The brownout detector is on again: a sagging supply restarts the Scout cleanly, before it can corrupt the flash,
  and the page shows "brownout" as the reason.

Note about WROVER Boards:
You will need to change pin definitions for the camera to function.
This also requires moving LED indicator to GPIO2 instead of GPIO4 or else crash :(
There are probably more sane pinouts for the WROVER as well such as 
setting motor driver pins to use GPIO pairs 12,14 for forward and 32,33 for reverse.
Search code comments for "WROVER"

*/

// Wi-Fi defaults. The Wi-Fi section of the web page overrides the passwords and the network to join,
// saving them on the Scout. Uploading with "Erase All Flash" enabled goes back to these.
// The Scout's own network (access point), at http://192.168.4.1:
const char* apName = "Scout32"; // Its name
const char* apPassword = ""; // Its password. Leave blank for an open network, otherwise at least 8 characters.
// A network to join at boot instead, e.g. your home Wi-Fi. If it can't, the Scout starts its own network.
const char* homeSsid = ""; // Leave blank to always start the Scout's own network
const char* homePassword = "";
const unsigned long joinTimeout = 15000; // How long to try joining it, in milliseconds
const char* hostname = "Scout32"; // Name shown in your router's list of devices

// Password the browser asks for when loading the web page, set from the page too. Any user name works.
// Leave blank for none, otherwise 8 to 63 plain characters.
const char* pagePassword = "";

//AP Settings
int channel = 11; // Channel for AP Mode
int hidden = 0; // Probably leave at zero
int maxconnection = 1; // Only allow one at a time

// Libraries. Requires ESP32 by Espressif core 3.x.
#include <WiFi.h>
#include "esp_wifi.h"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include <mutex>

// Camera Pin Definitions - Define to suit your board

// ESP32-CAM (Standard)
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

/*
// ESP32-WROVER
#define PWDN_GPIO_NUM -1
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 21
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27
#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 19
#define Y4_GPIO_NUM 18
#define Y3_GPIO_NUM 5
#define Y2_GPIO_NUM 4
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22
*/

// Webserver / Controls Function
void startCameraServer();
void checkFailsafe();
void sampleStats();
void loadSettings();
void startControllers();
String savedStringSetting(const char *key, const char *fallback);
void checkNewFirmware();
extern int lights; // Headlight brightness, defined in app_server.cpp

//Define Motor Driver GPIO Pins, for the DRV8833 (motors.cpp)
//These definitions work on WROVER as-is
//WROVER GPIO 12,14 for forward and 32,33 for reverse may look neater
extern const int MotorLeftForward = 12; // LF GPIO Pin, IN1
extern const int MotorRightForward = 15; // RF GPIO Pin, IN3
extern const int MotorLeftReverse = 13; // LR GPIO Pin, IN2
extern const int MotorRightReverse = 14; // RR GPIO Pin, IN4
extern const int MotorSleepPin = 2; // EEP (nSLEEP): the driver runs while it's high. WROVER: not with the LED on GPIO2

//The most of the battery's voltage the motors get, in %: their rated voltage / the battery's, at most 100.
//6 V motors on a 9 V battery: 66. Full speed on the page is this.
//To build with another value without changing this file, put it in local_config.h (git ignores it):
//  #define MOTOR_MAX_PERCENT 50
#if __has_include("local_config.h")
#include "local_config.h"
#endif
#ifndef MOTOR_MAX_PERCENT
#define MOTOR_MAX_PERCENT 66
#endif
static_assert(MOTOR_MAX_PERCENT > 0 && MOTOR_MAX_PERCENT <= 100, "MOTOR_MAX_PERCENT goes from 1 to 100");
extern const int MotorMaxPercent = MOTOR_MAX_PERCENT;

//Define LED GPIO Pin
extern const int LEDPIN = 4; // ESP32-CAM Integrated LED on GPIO4 - WROVER change to GPIO2

//PWM Channels
//Channels 0-7 are the ESP32's high-speed LEDC group, the camera XCLK uses the low-speed group
//(LEDC_TIMER_0 / LEDC_CHANNEL_0), so they can't collide. Avoid channel 8: it maps to low-speed channel 0.
//The motors use channels 0 to 3 (motors.cpp).
const int LEDPWM = 4; // LED PWM Channel

void initMotors(); // motors.cpp

// Wi-Fi state, shown on the web page
String wifiHome; // Network to join, empty if none
bool wifiFallback = false; // Couldn't join wifiHome, so started the Scout's own network instead

// Joins the configured network, or starts the Scout's own one if there is none or joining fails.
// Retries the network only at the next boot.
void startWiFi()
{
  String apPass = savedStringSetting("ap_pass", apPassword);
  wifiHome = savedStringSetting("wifi_ssid", homeSsid);
  WiFi.persistent(false); // The settings live in the Scout's settings, the Wi-Fi driver doesn't need its own copy
  WiFi.setHostname(hostname); // Before WiFi.mode(), which is when core 3.x applies it

  if (wifiHome.length() > 0) {
    String homePass = savedStringSetting("wifi_pass", homePassword);
    Serial.printf("Joining Wi-Fi network '%s'", wifiHome.c_str());
    WiFi.mode(WIFI_STA);
    // Looks at every channel and joins the strongest access point of the network, here and when reconnecting.
    // The default joins the first one it finds, which can be a far one when the network has several.
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.begin(wifiHome.c_str(), homePass.c_str());
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < joinTimeout) {
      delay(500);
      Serial.print(".");
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.print("Camera Ready! Use 'http://");
      Serial.print(WiFi.localIP());
      Serial.println("' to connect");
      return;
    }
    Serial.printf("Couldn't join '%s', starting the Scout's own network instead\n", wifiHome.c_str());
    WiFi.disconnect();
    wifiFallback = true;
  }

  Serial.printf("Starting Wi-Fi network '%s', %s\n", apName, apPass.length() > 0 ? "with a password" : "open (no password)");
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAP(apName, apPass.c_str(), channel, hidden, maxconnection)) {
    Serial.println("Couldn't start it. The password must be empty or 8 to 63 characters long.");
  }
  Serial.print("Camera Ready! Use 'http://");
  Serial.print(WiFi.softAPIP());
  Serial.println("' to connect");
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20); // A 20 MHz channel overlaps fewer neighbouring networks than 40 MHz
}

// Moving to a stronger access point while connected, called from loop(). The ESP32 stays on its access point until
// the link drops, even as the rover drives away from it. So when the rover has stopped for RoamStoppedMs after
// driving, and the signal is weaker than RoamBelowDbm, it scans for the network in the background. If another access
// point is RoamMarginDb stronger, it reconnects, which picks the strongest one (see startWiFi()), in a few seconds.
// Only once stopped: a scan holds up the video and the commands for about 3 s (measured). Only after driving: the
// access points around the rover don't change while it doesn't move. While driving, a link that drops reconnects to
// the strongest one anyway.
extern bool motorsRunning; // app_server.cpp
static const int RoamBelowDbm = -70;
static const int RoamMarginDb = 10; // Keeps it from going back and forth between two of about the same strength
static const unsigned long RoamStoppedMs = 2000;

static void roamCheck()
{
  static bool moved = true; // Since the last scan. True at first, for a check after startup
  static unsigned long stoppedAt = 0;
  if (wifiHome.length() == 0 || wifiFallback) return; // Not on the configured network
  int16_t found = WiFi.scanComplete();
  if (found == WIFI_SCAN_RUNNING) return;
  if (found >= 0) { // A scan finished
    int now = WiFi.RSSI(), best = -127;
    uint8_t current[6];
    WiFi.BSSID(current);
    for (int i = 0; i < found; i++) {
      if (memcmp(WiFi.BSSID(i), current, 6) && WiFi.RSSI(i) > best) best = WiFi.RSSI(i);
    }
    WiFi.scanDelete();
    if (WiFi.isConnected() && best >= now + RoamMarginDb) {
      Serial.printf("Moving to a stronger access point: %d dBm, from %d dBm\n", best, now);
      WiFi.reconnect();
    }
    return;
  }
  if (motorsRunning) {
    moved = true;
    stoppedAt = millis();
    return;
  }
  if (!moved || millis() - stoppedAt < RoamStoppedMs) return;
  if (!WiFi.isConnected() || WiFi.RSSI() >= RoamBelowDbm) return;
  moved = false;
  WiFi.scanNetworks(true, false, false, 100, 0, wifiHome.c_str()); // In the background, 100 ms per channel
}

// The camera sleeps while nobody watches, to save power: its clock stopped, which stops the sensor's output, the
// capture and its interrupts. Its buffers stay allocated, so waking it up can't fail for lack of memory, and the
// first frame comes within about 0.2 s. Not powered down through its PWDN pin: it then sent no more frames once
// woken, it would need setting up again. Anything using the camera calls cameraWake() first and cameraDone() after.
// It goes back to sleep CameraIdleMs after the last use, from loop(). Settings are kept while it sleeps.
static const unsigned long CameraIdleMs = 10000;
static std::mutex cameraLock;
static bool cameraAwake = true; // esp_camera_init() starts it
static int cameraUsers = 0;
static unsigned long cameraLastUse = 0;
static int64_t cameraWokeUs = 0;

// Returns when it woke (esp_timer_get_time()): frames taken before that were taken before it slept.
int64_t cameraWake()
{
  std::lock_guard<std::mutex> lock(cameraLock);
  cameraUsers++;
  if (!cameraAwake && esp_camera_sensor_get()) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 1); // The clock: duty 1 of 2 (1-bit resolution)
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    cameraAwake = true;
    cameraWokeUs = esp_timer_get_time();
  }
  return cameraWokeUs;
}

void cameraDone()
{
  std::lock_guard<std::mutex> lock(cameraLock);
  cameraUsers--;
  cameraLastUse = millis();
}

static void cameraIdleCheck()
{
  std::lock_guard<std::mutex> lock(cameraLock);
  if (!cameraAwake || cameraUsers > 0 || millis() - cameraLastUse < CameraIdleMs || !esp_camera_sensor_get()) return;
  ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
  cameraAwake = false;
}

void setup() 
{
  // 80 MHz, the lowest the Wi-Fi works at, saves power: the CPU is mostly idle (a few % load). It replaces the
  // board's "CPU Frequency" option. The bus stays at 80 MHz, so the motor PWM and the camera clock don't change.
  setCpuFrequencyMhz(80);
  // The motor pins first, set low: until then they float, held only by the chip's and the board's pull resistors,
  // which can turn a motor on. Not after the camera, as before, which takes a while to start.
  initMotors();
  // Core 3.x: ledcWrite() now takes the GPIO pin instead of the channel.
  ledcAttachChannel(LEDPIN, 5000, 8, LEDPWM); // 5000 hz PWM, 8-bit resolution.
  // Memory requests of 64 bytes and more go to PSRAM, not just those of 4 KB and more: the web server's buffers,
  // the network's while streaming, Bluetooth's. Internal memory is short with the camera and Bluetooth on: this
  // leaves about 50 KB free instead of 30, and a stream takes about 8 KB of it instead of 16. What has to be in
  // internal memory (Wi-Fi's DMA buffers, the camera's, task stacks) asks for it explicitly.
  heap_caps_malloc_extmem_enable(64);
  
  Serial.begin(115200);
  Serial.setDebugOutput(true);
  Serial.println();


// Camera configuration, for the AI Thinker ESP32-CAM pins above
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  // 24 MHz, not the usual 20: multiples of 20 MHz (2420, 2440, 2460) fall inside Wi-Fi channels 1, 6 and 11, and
  // with the camera running, the Wi-Fi slowed down or stopped answering. Multiples of 24 MHz miss those channels.
  config.xclk_freq_hz = 24000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST; // Always stream the freshest frame (lower latency)
  //init with high specs to pre-allocate larger buffers
  //JPEG buffers are sized from this frame size, so use the largest one the web UI offers (see FrameSizes in app_server.cpp)
  if(psramFound()){
    config.frame_size = FRAMESIZE_CIF;
    config.jpeg_quality = 10;
    config.fb_count = 2;
    config.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    config.frame_size = FRAMESIZE_CIF;
    config.jpeg_quality = 12;
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_DRAM;
    config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;
  }
  // camera init
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    // Keep going without video, so the Scout can still be driven
    Serial.printf("Camera init failed with error 0x%x, continuing without video\n", err);
  } else {
    //drop down frame size for higher initial frame rate
    sensor_t * s = esp_camera_sensor_get();
    s->set_framesize(s, FRAMESIZE_QVGA);
    // Flipped and mirrored, as upstream: that's rotation 0 for applyOrientation(), which applies the saved rotation and
    // mirror. Brightness, contrast and saturation are the defaults for the page's Picture settings.
    s->set_vflip(s, 1);
    s->set_hmirror(s, 1);
    s->set_brightness(s, 0);     // -2 to 2
    s->set_contrast(s, 1);       // -2 to 2
    s->set_saturation(s, 1);     // -2 to 2
    s->set_gainceiling(s, (gainceiling_t)2);  // 0 to 6
  }

  
  startWiFi();

  // Restore the settings saved from the web page (speed, trim, lights, camera...)
  loadSettings();

  //Flash LED as ready indicator
  //At least dimly (10 of 255), so it shows even with the lights off
  for (int i=0;i<5;i++) 
    {
      ledcWrite(LEDPIN,0);  // flash led
      delay(200);
      ledcWrite(LEDPIN,lights > 10 ? lights : 10);
      delay(200);    
    }       
  ledcWrite(LEDPIN,lights);

  //Start Webserver
  startCameraServer();
  checkNewFirmware(); // After an update: roll back unless the page confirms it
  startControllers(); // Bluetooth game controllers

}

void loop() {
  checkFailsafe(); // Stop the motors if the web page stopped sending commands
  sampleStats(); // Live stats for the web page's Status section
  cameraIdleCheck(); // Puts the camera to sleep once nobody watches
  roamCheck(); // Moves to a stronger access point when the signal gets weak
  delay(500);
}
