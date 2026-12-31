// Bluetooth game controllers, through Bluepad32 and BTstack (the Scout32Bluepad32 library,
// made by tools/bluepad32/make_library.py).
//
// Pairing: the page's "Pair" button scans for 60 seconds, until a controller in pairing mode connects.
// It's remembered (BTstack keeps its key, this file its address) and reconnects by itself when turned on.
// Other controllers are turned away. "Forget" removes all of them.
//
// Driving: the D-pad or the left stick, see controllerDrive() in app_server.cpp. Some controllers report
// their D-pad as the stick (8BitDo in Android mode). Controllers only send when something changes, so the
// failsafe can't wait for messages: the Scout stops when the controller lets go or disconnects, and
// a controller out of range or out of battery disconnects within about 2 seconds (the link supervision
// timeout).
//
// Bluetooth Classic controllers only. Bluetooth LE is off, as its memory is needed by Wi-Fi and the camera: with
// both on, the camera left about 7 KB of internal memory, and the page took 1 to 2 seconds to load.
//
// Off by default. To build them in, make the library (see the README), then set CONTROLLERS to 1 in
// local_config.h, next to this file, which git ignores:
//   #define CONTROLLERS 1
#if __has_include("local_config.h")
#include "local_config.h"
#endif
#ifndef CONTROLLERS
#define CONTROLLERS 0
#endif

#include <Arduino.h>

// The status leaves the controllers out of firmware without them, and the page hides them
extern const bool ControllersBuiltIn = CONTROLLERS; // extern: used by app_server.cpp

#if CONTROLLERS
#include <Preferences.h>
#include <atomic>
#include <mutex>
#include <Scout32Bluepad32.h>

void controllerDrive(bool up, bool down, bool left, bool right); // app_server.cpp
void controllerDisconnected();

// The core frees the Bluetooth controller's memory at boot for what isn't used: Bluetooth LE's (14 KB with the
// Classic-only mode set by make_library.py).
bool btClassicInUse() { return true; }
bool bleInUse() { return false; }

// Smaller stacks than the core's 8 KB, for the same reason. The loop used under 2 KB, the Bluetooth task under 3 KB,
// even while pairing.
SET_LOOP_TASK_STACK_SIZE(4096);

static const uint32_t PairingTime = 60000;       // How long "Pair" scans for, in milliseconds
static const uint16_t SupervisionTimeout = 3200; // Link loss detection, in 0.625 ms units: 2 seconds
static const int MaxPaired = 4;                  // Controllers remembered
static const int StickThreshold = 256;           // Stick movement that counts as a direction, of 512
static const int Slots = CONFIG_BLUEPAD32_MAX_DEVICES; // Controllers connected at once
// Sniff mode: the controller and the Scout would talk every 10 to 15 ms instead of constantly, leaving the radio
// to Wi-Fi in between. The Scout asks for it, but the 8BitDo Zero 2 refuses (Unsupported Remote Feature, with
// firmware 1.08, in Android and Switch modes), so its link stays active.
static const uint16_t SniffMin = 16, SniffMax = 24; // In 0.625 ms units
// Listening for a paired controller that turns on (page scan): 20 ms every 160 ms. With the ESP32's default,
// 11.25 ms every 1.28 s, Wi-Fi took the radio while the video streamed, and controllers often gave up after
// 45 seconds. Listening costs nothing while no controller is connected, but halves the video while one is,
// so the Scout stops listening once all its slots are taken. Set once at boot: changing it after a
// controller had connected left the video at half speed until a restart, even with the default put back.
static const uint16_t ScanInterval = 256, ScanWindow = 32; // In 0.625 ms units

// Paired controllers' addresses, saved as "controllers" in the "scout32" NVS namespace.
// Only used from the Bluetooth task.
static Preferences prefs;
static bd_addr_t paired[MaxPaired];
static int pairedCount = 0;

// What the page shows: read by the web server, written by the Bluetooth task
static std::mutex stateLock;
static char names[Slots][48]; // Connected controllers, "" if none
static int signals[Slots];    // Their signal, in dB below the good range (0: good), NoSignal until measured
static bool pairing = false;
static uint32_t pairingStart;

static uint8_t lastDirection[Slots]; // Each controller's, to act on changes only
static btstack_timer_source_t pairingTimer;
static btstack_timer_source_t signalTimer; // Measures the connected controllers' signal every second
static const int NoSignal = 127;
static std::atomic<bool> started{false}; // Set once BTstack runs: requests can be queued

static bool isPaired(const bd_addr_t addr)
{
    for (int i = 0; i < pairedCount; i++)
        if (!bd_addr_cmp(paired[i], addr)) return true;
    return false;
}

static void addPaired(const bd_addr_t addr)
{
    if (isPaired(addr)) return;
    if (pairedCount == MaxPaired) { // Forget the oldest
        memmove(paired[0], paired[1], (MaxPaired - 1) * sizeof(bd_addr_t));
        pairedCount--;
    }
    bd_addr_copy(paired[pairedCount++], addr);
    prefs.putBytes("controllers", paired, pairedCount * sizeof(bd_addr_t));
}

// Listens for paired controllers only while one more can connect. Bluetooth task only.
static void updateListening()
{
    int connected = 0;
    for (int i = 0; i < Slots; i++) {
        uni_hid_device_t *d = uni_hid_device_get_instance_for_idx(i);
        if (d && uni_bt_conn_is_connected(&d->conn)) connected++;
    }
    gap_connectable_control(connected < Slots);
}

static bool isPairing()
{
    std::lock_guard<std::mutex> lock(stateLock);
    return pairing;
}

static void stopPairing()
{
    btstack_run_loop_remove_timer(&pairingTimer);
    uni_bt_stop_scanning_unsafe();
    std::lock_guard<std::mutex> lock(stateLock);
    if (pairing) Serial.println("Controllers: pairing stopped");
    pairing = false;
}

static void pairingTimeout(btstack_timer_source_t *) { stopPairing(); }

// Asks the Bluetooth controller for each connected controller's signal. The answers come to onHciEvent(). Only for
// Bluetooth Classic: the radio then answers in dB below the good range, but in dBm for Bluetooth LE.
static void measureSignals(btstack_timer_source_t *)
{
    for (int i = 0; i < Slots; i++) {
        uni_hid_device_t *d = uni_hid_device_get_instance_for_idx(i);
        bool ready;
        {
            std::lock_guard<std::mutex> lock(stateLock);
            ready = names[i][0];
        }
        if (d && ready && uni_bt_conn_is_connected(&d->conn) && d->conn.protocol != UNI_BT_CONN_PROTOCOL_BLE)
            gap_read_rssi(d->conn.handle);
    }
    btstack_run_loop_set_timer(&signalTimer, 1000);
    btstack_run_loop_add_timer(&signalTimer);
}

// Stores the signal strengths, and logs the switches to and from sniff mode
static void onHciEvent(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    if (type != HCI_EVENT_PACKET) return;
    if (hci_event_packet_get_type(packet) == GAP_EVENT_RSSI_MEASUREMENT) {
        hci_con_handle_t handle = gap_event_rssi_measurement_get_con_handle(packet);
        int rssi = (int8_t)gap_event_rssi_measurement_get_rssi(packet);
        for (int i = 0; i < Slots; i++) {
            uni_hid_device_t *d = uni_hid_device_get_instance_for_idx(i);
            if (!d || d->conn.handle != handle) continue;
            std::lock_guard<std::mutex> lock(stateLock);
            if (names[i][0]) signals[i] = rssi;
        }
        return;
    }
    if (hci_event_packet_get_type(packet) != HCI_EVENT_MODE_CHANGE) return;
    uint8_t mode = hci_event_mode_change_get_mode(packet);
    Serial.printf("Controllers: link in %s mode, %.2f ms (status %u)\n", mode == 2 ? "sniff" : mode == 0 ? "active" : "hold",
                  hci_event_mode_change_get_interval(packet) * 0.625, hci_event_mode_change_get_status(packet));
}
static btstack_packet_callback_registration_t hciEvents = {.callback = onHciEvent};

// Bluepad32's callbacks, all called from the Bluetooth task

static void onInit(int, const char **) {}

static void onInitComplete()
{
    gap_set_link_supervision_timeout(SupervisionTimeout);
    hci_add_event_handler(&hciEvents);
    uni_bt_stop_scanning_unsafe(); // Only while pairing
    uni_bt_allow_incoming_connections(true); // Paired controllers connect to the Scout
    gap_set_page_scan_activity(ScanInterval, ScanWindow);
    btstack_run_loop_set_timer_handler(&signalTimer, measureSignals);
    measureSignals(&signalTimer);
    Serial.printf("Controllers: Bluetooth ready, %d paired\n", pairedCount);
    started = true;
}

static uni_error_t onDiscovered(bd_addr_t addr, const char *name, uint16_t cod, uint8_t rssi)
{
    if (!isPairing() && !isPaired(addr)) return UNI_ERROR_IGNORE_DEVICE;
    return UNI_ERROR_SUCCESS;
}

static void onConnected(uni_hid_device_t *d) {}

static uni_error_t onReady(uni_hid_device_t *d)
{
    int idx = uni_hid_device_get_idx_for_instance(d);
    if (idx < 0 || idx >= Slots) return UNI_ERROR_IGNORE_DEVICE;
    if (isPairing()) {
        addPaired(d->conn.btaddr);
        stopPairing(); // One controller per "Pair"
    } else if (!isPaired(d->conn.btaddr)) {
        Serial.printf("Controllers: refused %s, not paired\n", bd_addr_to_str(d->conn.btaddr));
        return UNI_ERROR_IGNORE_DEVICE;
    }
    Serial.printf("Controllers: %s connected (%s), %s\n", d->name, bd_addr_to_str(d->conn.btaddr),
                  gap_get_role(d->conn.handle) == HCI_ROLE_MASTER ? "central" : "peripheral");
    lastDirection[idx] = 0;
    if (gap_get_connection_type(d->conn.handle) == GAP_CONNECTION_ACL) // Bluetooth Classic
        gap_sniff_mode_enter(d->conn.handle, SniffMin, SniffMax, 4, 1);
    updateListening();
    std::lock_guard<std::mutex> lock(stateLock);
    snprintf(names[idx], sizeof(names[idx]), "%.47s", d->name[0] ? d->name : bd_addr_to_str(d->conn.btaddr));
    signals[idx] = NoSignal;
    return UNI_ERROR_SUCCESS;
}

static void onDisconnected(uni_hid_device_t *d)
{
    int idx = uni_hid_device_get_idx_for_instance(d);
    if (idx < 0 || idx >= Slots) return;
    {
        std::lock_guard<std::mutex> lock(stateLock);
        if (!names[idx][0]) return; // Refused, or dropped while connecting
        names[idx][0] = 0;
    }
    Serial.printf("Controllers: %s disconnected\n", d->name);
    updateListening();
    lastDirection[idx] = 0;
    controllerDisconnected();
}

enum { Up = 1, Down = 2, Left = 4, Right = 8 };

static void onData(uni_hid_device_t *d, uni_controller_t *ctl)
{
    if (ctl->klass != UNI_CONTROLLER_CLASS_GAMEPAD) return;
    int idx = uni_hid_device_get_idx_for_instance(d);
    if (idx < 0 || idx >= Slots) return;
    const uni_gamepad_t &gp = ctl->gamepad;
    uint8_t dir = 0;
    if ((gp.dpad & DPAD_UP) || gp.axis_y < -StickThreshold) dir |= Up;
    if ((gp.dpad & DPAD_DOWN) || gp.axis_y > StickThreshold) dir |= Down;
    if ((gp.dpad & DPAD_LEFT) || gp.axis_x < -StickThreshold) dir |= Left;
    if ((gp.dpad & DPAD_RIGHT) || gp.axis_x > StickThreshold) dir |= Right;
    if (dir == lastDirection[idx]) return;
    lastDirection[idx] = dir;
    controllerDrive(dir & Up, dir & Down, dir & Left, dir & Right);
}

static const uni_property_t *getProperty(uni_property_idx_t) { return NULL; }
static void onOobEvent(uni_platform_oob_event_t, void *) {}

static struct uni_platform platform = {
    .name = "Scout32",
    .init = onInit,
    .on_init_complete = onInitComplete,
    .on_device_discovered = onDiscovered,
    .on_device_connected = onConnected,
    .on_device_disconnected = onDisconnected,
    .on_device_ready = onReady,
    .on_controller_data = onData,
    .get_property = getProperty,
    .on_oob_event = onOobEvent,
};

// The web server's requests, run in the Bluetooth task

static void pairNow(void *)
{
    {
        std::lock_guard<std::mutex> lock(stateLock);
        pairing = true;
        pairingStart = millis();
    }
    Serial.println("Controllers: pairing for 60 seconds");
    btstack_run_loop_remove_timer(&pairingTimer);
    btstack_run_loop_set_timer_handler(&pairingTimer, pairingTimeout);
    btstack_run_loop_set_timer(&pairingTimer, PairingTime);
    btstack_run_loop_add_timer(&pairingTimer);
    uni_bt_start_scanning_and_autoconnect_unsafe();
}

static void forgetNow(void *)
{
    stopPairing();
    pairedCount = 0;
    prefs.remove("controllers");
    uni_bt_del_keys_unsafe();
    for (int i = 0; i < Slots; i++) {
        uni_hid_device_t *d = uni_hid_device_get_instance_for_idx(i);
        if (d && uni_bt_conn_is_connected(&d->conn)) {
            uni_hid_device_disconnect(d); // Calls onDisconnected()
            uni_hid_device_delete(d);
        }
    }
    Serial.println("Controllers: all forgotten");
}

static btstack_context_callback_registration_t pairRequest = {.callback = pairNow};
static btstack_context_callback_registration_t forgetRequest = {.callback = forgetNow};

// Called by the web server. They return false if Bluetooth isn't running.
bool pairController()
{
    if (!started) return false;
    btstack_run_loop_execute_on_main_thread(&pairRequest); // Ignored if already queued
    return true;
}

bool forgetControllers()
{
    if (!started) return false;
    btstack_run_loop_execute_on_main_thread(&forgetRequest);
    return true;
}

// For /status: copies the name of connected controller i (0 to Slots - 1) to out, "" if none, and its signal
// to signal: dB below the good range (0: good), 127 if not measured (yet, or Bluetooth LE). Returns false once i is past the last slot.
bool controllerName(int i, char *out, size_t len, int *signal)
{
    if (i < 0 || i >= Slots) return false;
    std::lock_guard<std::mutex> lock(stateLock);
    snprintf(out, len, "%s", names[i]);
    *signal = signals[i];
    return true;
}

// Seconds left to pair a controller, 0 if not pairing
int pairingLeft()
{
    std::lock_guard<std::mutex> lock(stateLock);
    uint32_t elapsed = millis() - pairingStart;
    return pairing && elapsed < PairingTime ? (PairingTime - elapsed + 999) / 1000 : 0;
}

static void bluetoothTask(void *)
{
    btstack_init(); // BTstack on the ESP32's own controller
    uni_platform_set_custom(&platform);
    uni_init(0, NULL);
    btstack_run_loop_execute(); // Doesn't return
}

// Called once from setup()
void startControllers()
{
    esp_log_level_set("bp32", ESP_LOG_INFO); // Bluepad32 logs its errors at INFO, which the core hides
    prefs.begin("scout32", false);
    if (prefs.isKey("controllers")) { // isKey(): getBytes() logs an error if missing
        pairedCount = prefs.getBytes("controllers", paired, sizeof(paired)) / sizeof(bd_addr_t);
    }
    // On core 0 like the Bluetooth controller, at the web server's priority
    if (xTaskCreatePinnedToCore(bluetoothTask, "bluetooth", 6144, NULL, 5, NULL, 0) != pdPASS) {
        Serial.println("Controllers: couldn't start Bluetooth");
    }
}

#else // Without controllers. Bluetooth stays off, and the core frees its memory.
bool pairController() { return false; }
bool forgetControllers() { return false; }
bool controllerName(int, char *, size_t, int *) { return false; }
int pairingLeft() { return 0; }
void startControllers() {}
#endif
