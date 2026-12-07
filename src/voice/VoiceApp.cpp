#include "voice/VoiceApp.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <M5Unified.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#include "core/Log.h"
#include "devices/DeviceManager.h"
#include "drivers/tuya/TuyaDiscovery.h"
#include "hardware/Board.h"
#include "network/WifiManager.h"
#include "profiles/Profile.h"
#include "storage/Storage.h"
#include "version.h"
#include "voice/VoiceUi.h"
#include "voice/WordStore.h"

namespace hd {
namespace voice {

namespace {
// Owned by the network task (as in Home Deck's Application.cpp).
DeviceManager gDevices;
WifiManager gWifi;
tuya::TuyaDiscovery gDiscovery;
AppConfig* gNetCfg = nullptr;
bool gMdnsUp = false;

constexpr uint32_t kCommandTimeoutMs = 10000;

// Where the encoder's 64,000-byte scratch goes. Measured on the Core2 (docs/voice.md): in internal
// RAM it left Wi-Fi unable to start ("wifi: failed to create task"); with it in PSRAM and Wi-Fi,
// screen and devices running, 30 KB of internal data RAM stays free and a word takes ~293 ms
// (tiny-voice: 227 ms with internal RAM and no Wi-Fi). Set to 1 only for a build without Wi-Fi.
#ifndef HD_VOICE_SCRATCH_INTERNAL
#define HD_VOICE_SCRATCH_INTERNAL 0
#endif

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

const char* cmdResult(ListenOutcome::Cmd c) {
    switch (c) {
        case ListenOutcome::Cmd::Sending: return "sending";
        case ListenOutcome::Cmd::Confirmed: return "confirmed";
        case ListenOutcome::Cmd::Failed: return "failed";
        case ListenOutcome::Cmd::NoAnswer: return "no-answer";
        case ListenOutcome::Cmd::NotSent: return "not-sent";
        default: return "-";
    }
}
}  // namespace

VoiceApp& app() {
    static VoiceApp a;
    return a;
}

int VoiceModel::indexOf(const char* id) const {
    for (uint8_t i = 0; config && i < config->deviceCount; ++i) {
        if (!strcmp(config->devices[i].id, id)) return i;
    }
    return -1;
}

bool VoiceModel::switchable(int i) const {
    const DeviceConfig& d = config->devices[i];
    return (d.driver == DriverType::TuyaLAN || d.driver == DriverType::Shelly) && (caps[i] & cap::Power);
}

void VoiceApp::begin() {
    // First, before Wi-Fi and the display take memory: the encoder's 64,000-byte scratch
    // (PSRAM by default, see HD_VOICE_SCRATCH_INTERNAL) and the recording buffer.
    engine().allocate(HD_VOICE_SCRATCH_INTERNAL);

    board().begin(true /* microphone */);
    HD_LOG("BOOT", "Home Deck Voice v%s (%s), voice model %s", HD_VERSION, HD_BUILD_DATE, tv::kModelName);
    HD_LOG("HARDWARE", "PSRAM %u KB, flash %u MB, CPU %u MHz", unsigned(ESP.getPsramSize() / 1024),
           unsigned(ESP.getFlashChipSize() / (1024 * 1024)), unsigned(ESP.getCpuFreqMHz()));
    HD_LOG("VOICE", "Encoder scratch %u bytes in %s", unsigned(sizeof(tv::EncoderScratch)),
           !engine().ready() ? "nowhere (out of memory)" : engine().scratchInternal() ? "internal RAM" : "PSRAM (slower)");

    configService().begin();  // Home Deck's config.json: the devices this build can switch
    words().begin();
    model_.config = psramNew<AppConfig>();
    refreshModelConfig();

    requests_ = xQueueCreate(8, sizeof(AppRequest));
    events_ = xQueueCreate(48, sizeof(AppEvent));
    voiceRequests_ = xQueueCreate(2, sizeof(VoiceRequest));
    voiceEvents_ = xQueueCreate(4, sizeof(VoiceEvent));

    vui::begin();

    gNetCfg = psramNew<AppConfig>();
    xTaskCreatePinnedToCore(networkTaskEntry, "hd-net", 12 * 1024, this, 5, nullptr, 0);
    xTaskCreatePinnedToCore(voiceTaskEntry, "hd-voice", 8 * 1024, this, 2, nullptr, 0);
    HD_LOG("BOOT", "Startup complete in %lu ms. Type `help` for serial commands.", (unsigned long)millis());
    printMemory("at startup, before Wi-Fi");
}

void VoiceApp::refreshModelConfig() {
    configService().snapshot(*model_.config);
    const AppConfig& c = *model_.config;
    for (uint8_t i = 0; i < kMaxDevices; ++i) {
        model_.states[i] = DeviceState();
        model_.caps[i] = 0;
        if (i >= c.deviceCount) continue;
        if (const profiles::IProfile* p = profiles::findProfile(c.devices[i].profile)) {
            model_.caps[i] = p->capabilities(c.devices[i].params);
        }
    }
    std::string ssid, pass;
    model_.wifiConfigured = WifiStore::load(ssid, pass);
    for (char& ch : pass) ch = '\0';
    copyStr(model_.ssid, ssid.c_str());
    HD_LOG("VOICE", "Using Home Deck's saved setup: %u device(s), Wi-Fi %s", c.deviceCount,
           model_.wifiConfigured ? "configured" : "not set up");

    board().setBrightness(c.settings.displayBrightness);
    board().setScreenTimeout(c.settings.screenTimeoutSeconds);
    board().setHapticsEnabled(c.settings.haptics);
    board().setLedEnabled(c.settings.ledFeedback);
}

// ------------------------------------------------------------------ UI task

uint32_t VoiceApp::sendCommand(DeviceCommand cmd) {
    if (++nextToken_ >= kSceneTokenFlag) nextToken_ = 1;
    cmd.token = nextToken_;
    AppRequest r;
    r.kind = RequestKind::Device;
    r.cmd = cmd;
    return xQueueSend(requests_, &r, 0) == pdTRUE ? cmd.token : 0;
}

bool VoiceApp::startCapture(Capture c) {
    if (captureActive_) return false;
    VoiceRequest r;
    r.op = VoiceRequest::Op::Capture;
    r.capture = c;
    r.seq = ++captureSeq_;
    if (xQueueSend(voiceRequests_, &r, 0) != pdTRUE) return false;
    captureActive_ = true;
    captureKind_ = c;
    captureGapMs_ = 0;
    lastLoopMs_ = millis();
    return true;
}

bool VoiceApp::listen() {
    if (words().count() == 0) {
        vui::toast("Teach a word first", false);
        printf("[LISTEN] not started: no words taught yet\n");
        return false;
    }
    if (!startCapture(Capture::Listen)) {
        vui::toast("Busy - try again", false);
        printf("[LISTEN] not started: busy\n");
        return false;
    }
    listen_ = ListenOutcome();
    listen_.stage = ListenOutcome::Stage::Recording;
    vui::onListenChanged();
    return true;
}

bool VoiceApp::recordTake() {
    if (!startCapture(Capture::Take)) {
        vui::toast("Busy - try again", false);
        return false;
    }
    return true;
}

void VoiceApp::runBench() {
    VoiceRequest r;
    r.op = VoiceRequest::Op::Bench;
    if (xQueueSend(voiceRequests_, &r, 0) != pdTRUE) printf("[BENCH] busy, try again\n");
}

void VoiceApp::applyEvent(const AppEvent& e) {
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
            if (e.ok && !model_.wifiUp) wifiUpSinceMs_ = millis();
            model_.wifiUp = e.ok;
            model_.rssi = int8_t(e.value);
            copyStr(model_.ip, e.ok ? e.text : "");
            if (e.deviceId[0]) {
                copyStr(model_.ssid, e.deviceId);
                model_.wifiConfigured = true;
            }
            break;
        case EventKind::CommandResult:
            if (listen_.cmd == ListenOutcome::Cmd::Sending && e.token == listen_.token) {
                listen_.rttMs = millis() - listen_.sentMs;
                listen_.cmd = e.ok ? ListenOutcome::Cmd::Confirmed : ListenOutcome::Cmd::Failed;
                copyStr(listen_.error, e.text);
                finishListen();
            } else if (!e.ok && e.text[0]) {
                vui::toast(e.text, false);
            }
            break;
        default:
            break;
    }
    vui::onEvent(e);
}

void VoiceApp::applyVoice(const VoiceEvent& e) {
    if (e.seq != captureSeq_) return;
    if (e.kind != VoiceEvent::Kind::Recorded) captureActive_ = false;
    if (e.capture == Capture::Listen) {
        if (e.kind == VoiceEvent::Kind::Recorded) {
            listen_.stage = ListenOutcome::Stage::Thinking;
            vui::onListenChanged();
        } else if (e.kind == VoiceEvent::Kind::Failed) {
            listen_.stage = ListenOutcome::Stage::Done;
            copyStr(listen_.decision, "mic-failed");
            copyStr(listen_.error, "The microphone didn't start");
            finishListen();
        } else {
            decide(e);
        }
    }
    vui::onVoice(e);
}

// What Listen does with a fingerprint: tiny-voice's decision, then the word's action.
void VoiceApp::decide(const VoiceEvent& e) {
    ListenOutcome& o = listen_;
    o.timing = e.timing;
    o.peak = e.peak;
    o.uiGapMs = captureGapMs_;
    o.heard = e.peak >= kQuietPeak;
    static float scores[kMaxWords];
    const uint32_t t0 = micros();
    const tv::Decision d = words().match(e.embedding, scores);
    o.matchUs = micros() - t0;
    o.score = d.score;
    o.margin = d.margin;
    o.reason = o.heard ? tv::reasonName(d.reason) : "too-quiet";
    o.recognized = o.heard && d.recognized;
    if (o.recognized) {
        copyStr(o.decision, "recognized");
    } else if (!o.heard) {
        copyStr(o.decision, "not-heard");
    } else {
        snprintf(o.decision, sizeof(o.decision), "not-sure(%s)", o.reason);
    }
    if (d.index >= 0) {
        const Word& w = words().at(d.index);
        copyStr(o.word, w.name);
        copyStr(o.wordId, w.id);
        copyStr(o.deviceId, w.deviceId);
        o.action = w.action;
    }
    o.stage = ListenOutcome::Stage::Done;
    if (!o.recognized) {
        finishListen();
        return;
    }
    const int di = model_.indexOf(o.deviceId);
    if (di < 0) {
        copyStr(o.device, "?");
        o.cmd = ListenOutcome::Cmd::NotSent;
        copyStr(o.error, "Its device is no longer in Home Deck");
        finishListen();
        return;
    }
    copyStr(o.device, model_.config->devices[di].name);
    DeviceCommand c;
    copyStr(c.deviceId, o.deviceId);
    c.type = o.action == WordAction::Toggle ? CommandType::TogglePower : CommandType::SetPower;
    c.value = o.action == WordAction::On ? 1 : 0;
    o.sentMs = millis();
    o.token = sendCommand(c);
    if (!o.token) {
        o.cmd = ListenOutcome::Cmd::NotSent;
        copyStr(o.error, "Busy - try again");
        finishListen();
        return;
    }
    o.cmd = ListenOutcome::Cmd::Sending;
    vui::onListenChanged();
}

// One serial line per Listen, once the outcome is final.
void VoiceApp::finishListen() {
    const ListenOutcome& o = listen_;
    const char* decision = o.decision;
    char command[64] = "none";
    if (o.recognized) snprintf(command, sizeof(command), "\"%s %s\"", o.device, actionVerb(o.action));
    char margin[16];
    if (words().count() > 1) {
        snprintf(margin, sizeof(margin), "%.3f", o.margin);
    } else {
        snprintf(margin, sizeof(margin), "n/a");  // one word: no runner-up
    }
    char rtt[16] = "-";
    if (o.cmd == ListenOutcome::Cmd::Confirmed || o.cmd == ListenOutcome::Cmd::Failed) snprintf(rtt, sizeof(rtt), "%u", unsigned(o.rttMs));
    printf("[LISTEN] best=\"%s\" score=%.3f margin=%s decision=%s command=%s result=%s rtt_ms=%s%s%s%s | peak=%.3f "
           "record_ms=%u frontend_ms=%.1f encoder_ms=%.1f match_ms=%.2f ui_gap_ms=%u wifi=%s words=%d\n",
           o.word, o.score, margin, decision, command, cmdResult(o.cmd), rtt, o.error[0] ? " error=\"" : "", o.error,
           o.error[0] ? "\"" : "", o.peak, unsigned(o.timing.recordMs), o.timing.frontendUs / 1000.0f,
           o.timing.encoderUs / 1000.0f, o.matchUs / 1000.0f, unsigned(o.uiGapMs), model_.wifiUp ? "up" : "down",
           words().count());
    if (o.cmd == ListenOutcome::Cmd::Confirmed) {
        board().haptic(Haptic::Success);
        board().led(LedSignal::Success);
    } else {
        board().haptic(Haptic::Error);
        if (o.recognized) board().led(LedSignal::Failure);
    }
    vui::onListenChanged();
}

void VoiceApp::printMemory(const char* when) {
    const VoiceModel& m = model_;
    // "Internal data RAM" is byte-addressable internal RAM: what task stacks, Wi-Fi and the
    // encoder scratch can use. The all-internal figure also counts IRAM, which they can't.
    constexpr uint32_t kData = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    printf("[MEMORY] %s: internal data RAM free %u B (lowest ever %u B, largest block %u B); all internal incl. "
           "IRAM %u B; PSRAM free %u B; encoder scratch %u B in %s; Wi-Fi %s, %u device(s), %d word(s)\n",
           when, unsigned(heap_caps_get_free_size(kData)), unsigned(heap_caps_get_minimum_free_size(kData)),
           unsigned(heap_caps_get_largest_free_block(kData)), unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)), unsigned(sizeof(tv::EncoderScratch)),
           engine().scratchInternal() ? "internal RAM" : "PSRAM", m.wifiUp ? "up" : "down",
           m.config ? m.config->deviceCount : 0, words().count());
}

void VoiceApp::printWords() {
    for (int i = 0; i < words().count(); ++i) {
        const Word& w = words().at(i);
        const int di = model_.indexOf(w.deviceId);
        printf("  %s  %-23s -> %s %s (%u takes)\n", w.id, w.name, di >= 0 ? model_.config->devices[di].name : w.deviceId,
               actionVerb(w.action), w.takes);
    }
    printf("%d word(s); threshold %.3f, margin %.3f; file: %s\n", words().count(), words().threshold(),
           words().margin(), words().loadStatus());
}

void VoiceApp::printDevices() {
    for (int i = 0; i < model_.config->deviceCount; ++i) {
        const DeviceConfig& d = model_.config->devices[i];
        const DeviceState& s = model_.states[i];
        printf("  %-20s %-8s %-11s power=%s%s\n", d.name,
               d.driver == DriverType::Shelly ? "shelly" : d.driver == DriverType::IR ? "ir" : "tuya",
               toString(s.connection), s.known ? (s.power ? "on" : "off") : "?",
               model_.switchable(i) ? "" : "  (not switchable by voice)");
    }
    printf("%u device(s) from Home Deck's config\n", model_.config->deviceCount);
}

void VoiceApp::handleCommand(char* line) {
    char* cmd = strtok(line, " \t\r");
    if (!cmd) return;
    char* a1 = strtok(nullptr, " \t\r");
    char* a2 = strtok(nullptr, " \t\r");
    if (!strcmp(cmd, "help")) {
        printf("commands: listen | words | devices | mem | bench | tap <x> <y> | btn <a|b|c> | shot\n");
    } else if (!strcmp(cmd, "listen")) {
        if (vui::current() != vui::PageId::Listen) vui::goTab(0);
        listen();
    } else if (!strcmp(cmd, "words")) {
        printWords();
    } else if (!strcmp(cmd, "devices")) {
        printDevices();
    } else if (!strcmp(cmd, "mem")) {
        printMemory("now");
    } else if (!strcmp(cmd, "bench")) {
        runBench();
    } else if (!strcmp(cmd, "tap") && a1 && a2) {
        vui::injectTap(atoi(a1), atoi(a2));
    } else if (!strcmp(cmd, "btn") && a1) {
        vui::pressButton(a1[0] == 'a' ? 0 : a1[0] == 'b' ? 1 : 2);
    } else if (!strcmp(cmd, "shot")) {
        vui::dumpScreen();
    } else {
        printf("unknown command; try: help\n");
    }
}

void VoiceApp::pollSerial() {
    while (Serial.available()) {
        const int ch = Serial.read();
        if (ch == '\n') {
            serialLine_[serialLen_] = '\0';
            serialLen_ = 0;
            handleCommand(serialLine_);
        } else if (serialLen_ < sizeof(serialLine_) - 1) {
            serialLine_[serialLen_++] = char(ch);
        }
    }
}

void VoiceApp::loopUi() {
    M5.update();
    const uint32_t now = millis();
    if (captureActive_) {
        const uint32_t gap = now - lastLoopMs_;
        if (gap > captureGapMs_) captureGapMs_ = gap;
        board().activity(now);  // keep the screen awake while listening
    }
    lastLoopMs_ = now;
    if (M5.Touch.getCount() > 0 || M5.BtnA.wasPressed() || M5.BtnB.wasPressed() || M5.BtnC.wasPressed()) {
        board().activity(now);
    }
    board().loop(now);
    pollSerial();

    AppEvent e;
    for (int i = 0; i < 16 && xQueueReceive(events_, &e, 0) == pdTRUE; ++i) applyEvent(e);
    static VoiceEvent v;  // ~300 bytes: off the stack
    while (xQueueReceive(voiceEvents_, &v, 0) == pdTRUE) applyVoice(v);

    if (listen_.cmd == ListenOutcome::Cmd::Sending && now - listen_.sentMs > kCommandTimeoutMs) {
        listen_.cmd = ListenOutcome::Cmd::NoAnswer;
        finishListen();
    }
    // Memory once everything runs: Wi-Fi up for 15 s, the screen and every device session started.
    if (!memoryReported_ && model_.wifiUp && now - wifiUpSinceMs_ > 15000) {
        memoryReported_ = true;
        printMemory("with Wi-Fi, screen and devices running");
    }

    vui::loop(now);
    vTaskDelay(pdMS_TO_TICKS(board().screenAsleep() ? 20 : 4));
}

// ------------------------------------------------------------------ voice task

void VoiceApp::postVoice(const VoiceEvent& e) {
    if (xQueueSend(voiceEvents_, &e, pdMS_TO_TICKS(200)) != pdTRUE) dropped_ = dropped_ + 1;
}

void VoiceApp::voiceTaskEntry(void* arg) { static_cast<VoiceApp*>(arg)->voiceLoop(); }

void VoiceApp::voiceLoop() {
    engine().startMic();
    static VoiceEvent ev;
    for (;;) {
        VoiceRequest r;
        if (xQueueReceive(voiceRequests_, &r, portMAX_DELAY) != pdTRUE) continue;
        if (r.op == VoiceRequest::Op::Bench) {
            bench();
            continue;
        }
        ev = VoiceEvent();
        ev.capture = r.capture;
        ev.seq = r.seq;
        if (!engine().ready() || !engine().record(ev.timing.recordMs)) {
            ev.kind = VoiceEvent::Kind::Failed;
            postVoice(ev);
            continue;
        }
        ev.peak = engine().peak();
        ev.kind = VoiceEvent::Kind::Recorded;
        postVoice(ev);
        engine().embed(ev.embedding, ev.timing);
        ev.kind = VoiceEvent::Kind::Embedded;
        postVoice(ev);
    }
}

// `bench`: the same synthetic clip as tiny-voice's bench, here with Wi-Fi, the
// screen and the device sessions running.
void VoiceApp::bench() {
    if (!engine().ready()) {
        printf("[BENCH] encoder not available (out of memory)\n");
        return;
    }
    engine().fillSynthetic();
    CaptureTiming t;
    float emb[kDim];
    engine().embed(emb, t);  // warm-up
    constexpr int kRuns = 10;
    uint32_t fe = 0, en = 0, best = UINT32_MAX, worst = 0;
    for (int r = 0; r < kRuns; ++r) {
        engine().embed(emb, t);
        fe += t.frontendUs;
        en += t.encoderUs;
        const uint32_t total = t.frontendUs + t.encoderUs;
        if (total < best) best = total;
        if (total > worst) worst = total;
    }
    printf("[BENCH] %d runs of a synthetic 1 s clip, CPU %u MHz, Wi-Fi %s: front end %.1f ms + encoder %.1f ms = "
           "%.1f ms per word (fastest %.1f, slowest %.1f); encoder scratch in %s\n",
           kRuns, unsigned(getCpuFrequencyMhz()), WiFi.isConnected() ? "connected" : "not connected",
           fe / 1000.0f / kRuns, en / 1000.0f / kRuns, (fe + en) / 1000.0f / kRuns, best / 1000.0f, worst / 1000.0f,
           engine().scratchInternal() ? "internal RAM" : "PSRAM");
}

// ------------------------------------------------------------------ network task

void VoiceApp::post(const AppEvent& e) {
    if (xQueueSend(events_, &e, 0) != pdTRUE) dropped_ = dropped_ + 1;
}

void VoiceApp::networkTaskEntry(void* arg) { static_cast<VoiceApp*>(arg)->networkLoop(); }

// The device side of Home Deck's network task: Wi-Fi, Tuya discovery, mDNS for
// Shelly, every device session. Commands arrive as AppRequests, results leave
// as AppEvents (CommandResult carries the token Listen is waiting for).
void VoiceApp::networkLoop() {
    gDevices.setSink([](const AppEvent& e, void* ctx) { static_cast<VoiceApp*>(ctx)->post(e); }, this);
    gDevices.setHostChanged(
        [](const char* id, const char* ip, const char* version, void*) {
            // Same as Home Deck: keep the shared config's addresses fresh.
            configService().mutate([&](AppConfig& c) {
                const int i = c.findDevice(id);
                if (i < 0) return false;
                if (!strcmp(c.devices[i].host, ip) && !strcmp(c.devices[i].protocolVersion, version)) return false;
                copyStr(c.devices[i].host, ip);
                copyStr(c.devices[i].protocolVersion, version);
                return true;
            });
        },
        nullptr);
    gDevices.setResolver(resolveShellyHost);
    configService().snapshot(*gNetCfg);
    gDevices.load(*gNetCfg);
    gWifi.begin();

    uint32_t lastWifiReport = 0;
    for (;;) {
        AppRequest r;
        if (xQueueReceive(requests_, &r, pdMS_TO_TICKS(5)) == pdTRUE) {
            do {
                if (r.kind == RequestKind::Device) gDevices.execute(r.cmd);
            } while (xQueueReceive(requests_, &r, 0) == pdTRUE);
        }
        const uint32_t now = millis();
        gWifi.loop(now);
        const bool changed = gWifi.changed();
        if (changed) {
            if (gWifi.connected() && !gMdnsUp) {
                gMdnsUp = MDNS.begin("homedeck");
                HD_LOG("NETWORK", "mDNS %s", gMdnsUp ? "started" : "failed to start");
            }
            if (gWifi.connected()) {
                gDiscovery.start([](const tuya::BeaconInfo& b, void*) { gDevices.onBeacon(b); }, nullptr);
            } else {
                gDiscovery.stop();
            }
            gDevices.setNetworkUp(gWifi.connected());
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
        if (gWifi.connected()) gDiscovery.poll(now);
        gDevices.loop(now);
    }
}

}  // namespace voice
}  // namespace hd
