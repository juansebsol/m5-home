#include "app/Application.h"

#include <Arduino.h>
#include <M5Unified.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <cstring>
#include <new>

#include "core/Log.h"
#include "devices/DeviceManager.h"
#include "drivers/ir/IrPort.h"
#include "drivers/shelly/ShellyApi.h"
#include "drivers/shelly/ShellySession.h"
#include "drivers/tuya/TuyaDiscovery.h"
#include "hardware/Board.h"
#include "network/WifiManager.h"
#include "profiles/Profile.h"
#include "provisioning/SerialProvisioning.h"
#include "storage/Storage.h"
#include "ui/Ui.h"
#include "version.h"

#if HD_VOICE
#include "voice/VoiceService.h"
#endif

namespace hd {

namespace {
// Objects owned exclusively by the network task.
DeviceManager gDevices;
WifiManager gWifi;
tuya::TuyaDiscovery gDiscovery;
AppConfig* gNetCfg = nullptr;
bool gMdnsUp = false;
ir::IrPort gIr;
bool gIrLearning = false;

bool sendIr(const ir::Signal& s, const char*& error) { return gIr.send(s, error); }

// mDNS host lookup for Shelly devices ("shellyplugus-a0a3b3b8f200" -> IP). Blocks up to 2 s.
bool resolveShellyHost(const char* id, char* ipOut, size_t ipLen) {
    if (!gMdnsUp || !id || !id[0]) return false;
    const IPAddress ip = MDNS.queryHost(id, 2000);
    if (ip == IPAddress(0, 0, 0, 0)) return false;
    snprintf(ipOut, ipLen, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    return true;
}

template <typename T>
T* psramNew() {
    void* mem = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) mem = malloc(sizeof(T));
    return new (mem) T();
}
}  // namespace

Application& app() {
    static Application a;
    return a;
}

int UiModel::indexOf(const char* id) const {
    for (uint8_t i = 0; config && i < config->deviceCount; ++i) {
        if (!strcmp(config->devices[i].id, id)) return i;
    }
    return -1;
}

void Application::begin() {
#if HD_VOICE
    // Before Wi-Fi and the display take memory: the voice encoder's buffers.
    voice::service().allocate();
    board().begin(true /* microphone */);
#else
    board().begin();
#endif
    HD_LOG("BOOT", "Home Deck v%s (%s)", HD_VERSION, HD_BUILD_DATE);
    HD_LOG("HARDWARE", "Heap %u KB free, PSRAM %u KB (%u KB free), flash %u MB, CPU %u MHz",
           unsigned(ESP.getFreeHeap() / 1024), unsigned(ESP.getPsramSize() / 1024),
           unsigned(ESP.getFreePsram() / 1024), unsigned(ESP.getFlashChipSize() / (1024 * 1024)),
           unsigned(ESP.getCpuFreqMHz()));
    if (!ESP.getPsramSize()) HD_LOGE("PSRAM not detected");

    configService().begin();
    model_.config = psramNew<AppConfig>();
    refreshModelConfig();

    requests_ = xQueueCreate(16, sizeof(AppRequest));
    events_ = xQueueCreate(48, sizeof(AppEvent));
#if HD_VOICE
    voice::service().begin();  // taught words, the voice task (microphone + encoder)
#endif

    ui::begin();
    provisioning().begin();

    gNetCfg = psramNew<AppConfig>();
    xTaskCreatePinnedToCore(networkTaskEntry, "hd-net", 12 * 1024, this, 5, nullptr, 0);
    HD_LOG("BOOT", "Startup complete in %lu ms", (unsigned long)millis());
}

void Application::refreshModelConfig() {
    // Preserve live state for devices that still exist after a config change.
    static DeviceState prev[kMaxDevices];
    static char prevIds[kMaxDevices][kIdLen];
    const uint8_t prevCount = model_.config->deviceCount;
    for (uint8_t i = 0; i < prevCount; ++i) {
        prev[i] = model_.states[i];
        copyStr(prevIds[i], model_.config->devices[i].id);
    }
    configService().snapshot(*model_.config);
    const AppConfig& c = *model_.config;
    for (uint8_t i = 0; i < kMaxDevices; ++i) {
        model_.states[i] = DeviceState();
        model_.caps[i] = 0;
        if (i >= c.deviceCount) continue;
        for (uint8_t k = 0; k < prevCount; ++k) {
            if (!strcmp(prevIds[k], c.devices[i].id)) model_.states[i] = prev[k];
        }
        if (const profiles::IProfile* p = profiles::findProfile(c.devices[i].profile)) {
            model_.caps[i] = p->capabilities(c.devices[i].params);
        }
    }
    model_.configRevision = configService().revision();
    std::string ssid, pass;
    model_.wifiConfigured = WifiStore::load(ssid, pass);
    copyStr(model_.ssid, ssid.c_str());

    board().setBrightness(c.settings.displayBrightness);
    board().setScreenTimeout(c.settings.screenTimeoutSeconds);
    board().setHapticsEnabled(c.settings.haptics);
    board().setLedEnabled(c.settings.ledFeedback);
}

// ------------------------------------------------------------------ UI task

uint32_t Application::sendCommand(DeviceCommand cmd) {
    if (++nextToken_ >= kSceneTokenFlag) nextToken_ = 1;
    cmd.token = nextToken_;
    AppRequest r;
    r.kind = RequestKind::Device;
    r.cmd = cmd;
    if (xQueueSend(requests_, &r, 0) != pdTRUE) {
        ui::toast("Busy - try again", false);
        return 0;
    }
    return cmd.token;
}

void Application::runScene(const char* sceneId) {
    AppRequest r;
    r.kind = RequestKind::RunScene;
    copyStr(r.sceneId, sceneId);
    xQueueSend(requests_, &r, 0);
}

void Application::reloadConfig() {
    refreshModelConfig();
    AppRequest r;
    r.kind = RequestKind::ReloadConfig;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
    ui::onConfigChanged();
}

void Application::reconnectWifi() {
    refreshModelConfig();
    AppRequest r;
    r.kind = RequestKind::WifiReconnect;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::tryWifi(const char* ssid, const char* password) {
    AppRequest r;
    r.kind = RequestKind::WifiTry;
    copyStr(r.ssid, ssid);
    copyStr(r.password, password);
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
    memset(r.password, 0, sizeof(r.password));
}

void Application::postImportUpdate() {
    AppEvent e;
    e.kind = EventKind::ImportUpdate;
    post(e);
}

void Application::requestDiscovered() {
    AppRequest r;
    r.kind = RequestKind::ListDiscovered;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::requestShellyScan() {
    AppRequest r;
    r.kind = RequestKind::ShellyScan;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::testShelly(int index, bool on) {
    AppRequest r;
    r.kind = RequestKind::ShellyTest;
    r.index = uint8_t(index);
    r.on = on;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::learnIr() {
    AppRequest r;
    r.kind = RequestKind::IrLearn;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::cancelIr() {
    AppRequest r;
    r.kind = RequestKind::IrCancel;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::testIrCapture() {
    AppRequest r;
    r.kind = RequestKind::IrTest;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::irSelfTest() {
    AppRequest r;
    r.kind = RequestKind::IrSelfTest;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::requestWifiScan() {
    AppRequest r;
    r.kind = RequestKind::WifiScan;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::printNetworkDiagnostics() {
    AppRequest r;
    r.kind = RequestKind::Diagnostics;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::printDiscovered() {
    AppRequest r;
    r.kind = RequestKind::Discovered;
    xQueueSend(requests_, &r, pdMS_TO_TICKS(50));
}

void Application::applyEvent(const AppEvent& e) {
    switch (e.kind) {
        case EventKind::DeviceState: {
            int i = e.index;
            if (i >= model_.config->deviceCount || strcmp(model_.config->devices[i].id, e.deviceId) != 0) {
                i = model_.indexOf(e.deviceId);
            }
            if (i >= 0) model_.states[i] = e.state;
            break;
        }
        case EventKind::Wifi:
            model_.wifiUp = e.ok;
            model_.rssi = int8_t(e.value);
            copyStr(model_.ip, e.ok ? e.text : "");
            copyStr(model_.wifiError, e.ok ? "" : e.text);
            if (e.deviceId[0]) {
                copyStr(model_.ssid, e.deviceId);
                model_.wifiConfigured = true;
            }
            break;
        case EventKind::CommandResult:
            if (!e.ok) {
                board().haptic(Haptic::Error);
                board().led(LedSignal::Failure);
            } else {
                board().led(LedSignal::Success);
            }
            break;
        case EventKind::SceneResult:
            board().haptic(e.ok ? Haptic::Success : Haptic::Error);
            board().led(e.ok ? LedSignal::Success : LedSignal::Failure);
            break;
        default:
            break;
    }
#if HD_VOICE
    voice::service().onEvent(e);  // a Listen waiting for its device command
#endif
    ui::onEvent(e);
    provisioning().onEvent(e);
}

void Application::loopUi() {
    M5.update();
    const uint32_t now = millis();
    if (M5.Touch.getCount() > 0 || M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnC.wasPressed()) {
        board().activity(now);
    }
    board().loop(now);
    provisioning().poll();

    AppEvent e;
    for (int i = 0; i < 16 && xQueueReceive(events_, &e, 0) == pdTRUE; ++i) applyEvent(e);
#if HD_VOICE
    voice::service().loop(now);
#endif

    ui::loop(now);
    // Yield; LVGL timers run at ~60 Hz while the screen is awake.
    vTaskDelay(pdMS_TO_TICKS(board().screenAsleep() ? 20 : 4));
}

// ------------------------------------------------------------------ network task

void Application::post(const AppEvent& e) {
    if (xQueueSend(events_, &e, 0) != pdTRUE) ++dropped_;
}

void Application::networkTaskEntry(void* arg) {
    static_cast<Application*>(arg)->networkLoop();
}

void Application::handleRequest(const AppRequest& r) {
    switch (r.kind) {
        case RequestKind::Device:
            if (r.cmd.type == CommandType::Rediscover) {
                bool found = false;
                if (gDevices.resolveShelly(r.cmd.deviceId, found)) {
                    AppEvent e;
                    e.kind = EventKind::CommandResult;
                    e.token = r.cmd.token;
                    e.ok = found;
                    copyStr(e.deviceId, r.cmd.deviceId);
                    copyStr(e.text, found ? "Address refreshed" : "Not found on the network");
                    post(e);
                    break;
                }
                for (size_t i = 0; i < gDiscovery.seenCount(); ++i) {
                    if (!strcmp(gDiscovery.seen(i).info.gwId, r.cmd.deviceId)) {
                        gDevices.onBeacon(gDiscovery.seen(i).info);
                        found = true;
                    }
                }
                AppEvent e;
                e.kind = EventKind::CommandResult;
                e.token = r.cmd.token;
                e.ok = found;
                copyStr(e.deviceId, r.cmd.deviceId);
                copyStr(e.text, found ? "Address refreshed from discovery" : "Not seen yet - waiting for broadcast");
                post(e);
            } else {
                gDevices.execute(r.cmd);
            }
            break;
        case RequestKind::RunScene:
            gDevices.runScene(r.sceneId);
            break;
        case RequestKind::ReloadConfig:
            configService().snapshot(*gNetCfg);
            gDevices.load(*gNetCfg);
            break;
        case RequestKind::WifiReconnect:
            gWifi.reconfigure();
            break;
        case RequestKind::Diagnostics:
            printf("[DIAG] wifi=%s ssid=\"%s\" ip=%s rssi=%d beacons=%u seen=%u dropped_events=%u\n",
                   gWifi.connected() ? "up" : "down", gWifi.ssid().c_str(), gWifi.ip().c_str(), gWifi.rssi(),
                   unsigned(gDiscovery.beaconCount()), unsigned(gDiscovery.seenCount()), unsigned(dropped_));
            gDevices.printDiagnostics();
            break;
        case RequestKind::WifiScan: {
            // Blocking scan (~2-4 s) on the task that owns the radio.
            gWifi.prepareForScan(millis());
            const int n = WiFi.scanNetworks(false, false);
            HD_LOG("WIFI", "Scan found %d access point(s)", n);
            int count = 0;
            for (int i = 0; i < n; ++i) {
                String ssid = WiFi.SSID(i);
                if (ssid.isEmpty() || ssid.length() > 32) continue;
                const int8_t rssi = int8_t(WiFi.RSSI(i));
                int k = 0;  // mesh systems advertise one SSID from many nodes: keep the strongest
                while (k < count && strcmp(scan_[k].ssid, ssid.c_str()) != 0) ++k;
                if (k < count) {
                    if (rssi > scan_[k].rssi) scan_[k].rssi = rssi;
                    continue;
                }
                if (count >= kMaxScannedNetworks) continue;
                copyStr(scan_[count].ssid, ssid.c_str());
                scan_[count].rssi = rssi;
                scan_[count].secured = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
                ++count;
            }
            WiFi.scanDelete();
            for (int a = 1; a < count; ++a) {  // strongest first
                ScannedNetwork v = scan_[a];
                int b = a - 1;
                while (b >= 0 && scan_[b].rssi < v.rssi) { scan_[b + 1] = scan_[b]; --b; }
                scan_[b + 1] = v;
            }
            scanCount_ = count;
            AppEvent e;
            e.kind = EventKind::WifiScanDone;
            e.value = n < 0 ? n : count;
            post(e);
            break;
        }
        case RequestKind::WifiTry: {
            AppRequest copy = r;
            gWifi.tryCredentials(copy.ssid, copy.password);
            memset(copy.password, 0, sizeof(copy.password));
            break;
        }
        case RequestKind::ListDiscovered: {
            const uint32_t now = millis();
            int n = 0;
            for (size_t i = 0; i < gDiscovery.seenCount() && n < kMaxDiscovered; ++i) {
                const auto& sd = gDiscovery.seen(i);
                DiscoveredDevice& d = disc_[n++];
                copyStr(d.id, sd.info.gwId);
                copyStr(d.ip, sd.info.ip);
                copyStr(d.version, sd.info.version);
                copyStr(d.productKey, sd.info.productKey);
                d.ageMs = now - sd.lastSeenMs;
            }
            discCount_ = n;
            AppEvent e;
            e.kind = EventKind::DiscoveredList;
            e.value = n;
            post(e);
            break;
        }
        case RequestKind::ShellyScan:
            scanShelly();
            break;
        case RequestKind::ShellyTest:
            runShellyTest(r.index, r.on);
            break;
        case RequestKind::IrLearn:
            gIr.startLearning(millis(), 20000);
            gIrLearning = true;
            break;
        case RequestKind::IrCancel:
            gIr.stopLearning();
            gIrLearning = false;
            break;
        case RequestKind::IrSelfTest: {
            ir::Signal probe = irCapture_;
            if (probe.count == 0) {  // nothing learned this boot: a synthetic NEC frame
                probe.protocol = ir::Protocol::Nec;
                probe.bits = 32;
                probe.code = 0xF708FB04u;
            }
            ir::Signal heard;
            const char* err = nullptr;
            const bool ok = gIr.selfTest(probe, heard, err);
            printf("@HD {\"event\":\"irSelfTest\",\"ok\":%s,\"sent\":\"%s\",\"heard\":\"%s\",\"error\":\"%s\"}\n",
                   ok ? "true" : "false", ir::describe(probe).c_str(), ok ? ir::describe(heard).c_str() : "",
                   err ? err : "");
            break;
        }
        case RequestKind::IrTest: {
            AppEvent e;
            e.kind = EventKind::IrTestDone;
            const char* err = nullptr;
            e.ok = irCapture_.count > 0 && gIr.send(irCapture_, err);
            if (!e.ok) copyStr(e.text, err ? err : "Nothing captured yet");
            post(e);
            break;
        }
        case RequestKind::Discovered:
            for (size_t i = 0; i < gDiscovery.seenCount(); ++i) {
                const auto& s = gDiscovery.seen(i);
                printf("@HD {\"event\":\"discovered\",\"id\":\"%s\",\"ip\":\"%s\",\"version\":\"%s\",\"productKey\":\"%s\",\"ageMs\":%lu}\n",
                       s.info.gwId, s.info.ip, s.info.version, s.info.productKey,
                       (unsigned long)(millis() - s.lastSeenMs));
            }
            printf("@HD {\"event\":\"discovered-end\",\"count\":%u}\n", unsigned(gDiscovery.seenCount()));
            break;
    }
}

// Finds Shelly devices with mDNS (Gen2+ advertise _shelly._tcp, Gen1 only
// _http._tcp with a "shelly..." host name), then reads each one's identity and
// switch state. Blocks the network task for ~4-7 s; only runs on request.
void Application::scanShelly() {
    if (gWifi.connected() && !gMdnsUp) gMdnsUp = MDNS.begin("homedeck");
    if (!gWifi.connected() || !gMdnsUp) {
        HD_LOG("SHELLY", "Scan skipped: %s", gWifi.connected() ? "mDNS unavailable" : "Wi-Fi down");
        shellyCount_ = 0;
        AppEvent e;
        e.kind = EventKind::ShellyScanDone;
        e.value = -1;
        post(e);
        return;
    }
    struct Hit {
        char ip[16];
        char host[40];
    };
    static Hit hits[kMaxShelly];
    int hitCount = 0;
    auto collect = [&](const char* service, bool requireShellyName) {
        const int n = MDNS.queryService(service, "tcp");
        for (int i = 0; i < n && hitCount < kMaxShelly; ++i) {
            String host = MDNS.hostname(i);
            if (requireShellyName && !host.substring(0, 6).equalsIgnoreCase("shelly")) continue;
            const IPAddress a = MDNS.address(i);
            if (a == IPAddress(0, 0, 0, 0)) continue;
            char ip[16];
            snprintf(ip, sizeof(ip), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
            bool dup = false;
            for (int k = 0; k < hitCount; ++k) dup |= !strcmp(hits[k].ip, ip);
            if (dup) continue;
            copyStr(hits[hitCount].ip, ip);
            copyStr(hits[hitCount].host, host.c_str());
            ++hitCount;
        }
    };
    collect("shelly", false);
    collect("http", true);
    HD_LOG("SHELLY", "mDNS found %d Shelly device(s)", hitCount);

    int count = 0;
    std::string body;
    int status = 0;
    for (int i = 0; i < hitCount; ++i) {
        shelly::Info info;
        if (!shelly::fetchBlocking(hits[i].ip, "/shelly", status, body) || status != 200 ||
            !shelly::parseInfo(body.data(), body.size(), info)) {
            HD_LOG("SHELLY", "%s (%s) did not answer /shelly", hits[i].host, hits[i].ip);
            continue;
        }
        ShellyFound& f = shelly_[count++];
        f = ShellyFound();
        if (info.id[0]) {
            copyStr(f.id, info.id);
        } else {  // Gen1: the mDNS host name is the device ID
            std::string id = hits[i].host;
            for (char& ch : id) ch = char(tolower(static_cast<unsigned char>(ch)));
            copyStr(f.id, id.c_str());
        }
        copyStr(f.ip, hits[i].ip);
        copyStr(f.name, info.name);
        copyStr(f.model, shelly::friendlyModel(info).c_str());
        f.gen = info.gen;
        f.type = shelly::deviceTypeFor(info);
        f.authEnabled = info.authEnabled;
        shelly::Status st;
        if (!f.authEnabled && shelly::fetchBlocking(f.ip, shelly::statusPath(f.gen, 0), status, body) &&
            status == 200 && shelly::parseStatus(body.data(), body.size(), f.gen, 0, st)) {
            f.statusOk = true;
            f.output = st.output;
            f.hasMeter = st.hasMeter;
            f.powerDw = st.powerDw;
        }
        gDevices.onShellySeen(f.id, f.ip);  // keeps already-added devices' addresses fresh
        HD_LOG("SHELLY", "%s \"%s\" %s gen%u at %s%s", f.id, f.name, f.model, f.gen, f.ip,
               f.authEnabled ? " (password set)" : "");
    }
    shellyCount_ = count;
    AppEvent e;
    e.kind = EventKind::ShellyScanDone;
    e.value = count;
    post(e);
}

void Application::runShellyTest(uint8_t index, bool on) {
    AppEvent e;
    e.kind = EventKind::ShellyTestDone;
    e.index = index;
    if (index >= shellyCount_) {
        copyStr(e.text, "Device list changed");
        post(e);
        return;
    }
    ShellyFound& f = shelly_[index];
    std::string body;
    int status = 0;
    if (!shelly::fetchBlocking(f.ip, shelly::setPath(f.gen, 0, on), status, body)) {
        copyStr(e.text, "Couldn't reach the device");
    } else if (status == 401) {
        copyStr(e.text, "Device needs a password");
    } else if (status != 200 || !shelly::parseSetReply(body.data(), body.size(), f.gen)) {
        copyStr(e.text, "Device rejected the command");
    } else {
        e.ok = true;
        f.output = on;
        shelly::Status st;
        if (shelly::fetchBlocking(f.ip, shelly::statusPath(f.gen, 0), status, body) && status == 200 &&
            shelly::parseStatus(body.data(), body.size(), f.gen, 0, st)) {
            f.statusOk = true;
            f.output = st.output;
            f.hasMeter = st.hasMeter;
            f.powerDw = st.powerDw;
        }
        HD_LOG("SHELLY", "Test: %s turned %s", f.id, on ? "on" : "off");
    }
    post(e);
}

void Application::networkLoop() {
    gDevices.setSink([](const AppEvent& e, void* ctx) { static_cast<Application*>(ctx)->post(e); }, this);
    gDevices.setHostChanged(
        [](const char* id, const char* ip, const char* version, void*) {
            configService().mutate([&](AppConfig& c) {
                int i = c.findDevice(id);
                if (i < 0) return false;
                if (!strcmp(c.devices[i].host, ip) && !strcmp(c.devices[i].protocolVersion, version)) return false;
                copyStr(c.devices[i].host, ip);
                copyStr(c.devices[i].protocolVersion, version);
                return true;
            });
        },
        nullptr);

    gDevices.setResolver(resolveShellyHost);
    gDevices.setIrSender(sendIr);
    {
        int rx = -1, tx = -1;
        if (IrStore::loadPins(rx, tx)) {
            gIr.configure(rx, tx);
            irPort_ = gIr.portName();
            HD_LOG("IR", "IR unit on port %c (receiver GPIO%d, LED GPIO%d)", irPort_, rx, tx);
        }
    }
    configService().snapshot(*gNetCfg);
    gDevices.load(*gNetCfg);
    gWifi.begin();

    uint32_t lastWifiReport = 0;
    for (;;) {
        AppRequest r;
        if (xQueueReceive(requests_, &r, pdMS_TO_TICKS(5)) == pdTRUE) {
            handleRequest(r);
            while (xQueueReceive(requests_, &r, 0) == pdTRUE) handleRequest(r);
        }
        const uint32_t now = millis();
        gWifi.loop(now);
        const bool changed = gWifi.changed();
        if (changed) {
            if (gWifi.connected() && !gMdnsUp) {
                gMdnsUp = MDNS.begin("homedeck");
                HD_LOG("NETWORK", "mDNS %s", gMdnsUp ? "started (homedeck.local)" : "failed to start");
            }
            if (gWifi.connected()) {
                gDiscovery.start([](const tuya::BeaconInfo& b, void*) { gDevices.onBeacon(b); }, nullptr);
            } else {
                gDiscovery.stop();
            }
            gDevices.setNetworkUp(gWifi.connected());
        }
        const WifiManager::TrialResult trial = gWifi.takeTrialResult();
        if (trial != WifiManager::TrialResult::Pending) {
            AppEvent e;
            e.kind = EventKind::WifiTryResult;
            e.ok = trial == WifiManager::TrialResult::Connected;
            copyStr(e.text, trial == WifiManager::TrialResult::WrongPassword ? "Incorrect password"
                            : trial == WifiManager::TrialResult::NotFound    ? "Network not found"
                            : trial == WifiManager::TrialResult::Failed      ? "No response from the network"
                                                                             : "");
            post(e);
        }
        if (changed || now - lastWifiReport > 10000) {
            lastWifiReport = now;
            AppEvent e;
            e.kind = EventKind::Wifi;
            e.ok = gWifi.connected();
            e.value = gWifi.rssi();
            copyStr(e.text, gWifi.connected() ? gWifi.ip().c_str() : gWifi.lastError());
            copyStr(e.deviceId, gWifi.ssid().c_str());
            post(e);
        }
        if (gIrLearning) {
            const ir::IrPort::LearnState st = gIr.poll(now);
            if (st == ir::IrPort::LearnState::Captured || st == ir::IrPort::LearnState::TimedOut) {
                gIrLearning = false;
                AppEvent e;
                e.kind = EventKind::IrLearned;
                e.ok = st == ir::IrPort::LearnState::Captured;
                if (e.ok) {
                    irCapture_ = gIr.captured();
                    if (gIr.pinsChanged()) {
                        IrStore::savePins(gIr.rxPin(), gIr.txPin());
                        irPort_ = gIr.portName();
                    }
                    copyStr(e.text, ir::describe(irCapture_).c_str());
                } else {
                    copyStr(e.text, "No signal received");
                }
                post(e);
            }
        }
        if (gWifi.connected()) gDiscovery.poll(now);
        gDevices.loop(now);
    }
}

}  // namespace hd
