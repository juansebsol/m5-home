#include "voice/VoiceService.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>

#include "app/Application.h"
#include "core/Log.h"
#include "hardware/Board.h"
#include "ui/Ui.h"
#include "voice/WordStore.h"

namespace hd {
namespace voice {

namespace {

constexpr uint32_t kCommandTimeoutMs = 10000;

// Where the encoder's 64,000-byte scratch goes. Measured on the Core2 (docs/voice.md): in internal
// RAM it left Wi-Fi unable to start ("wifi: failed to create task"); in PSRAM, with Wi-Fi, screen
// and devices running, a word took ~293 ms (tiny-voice: 227 ms with internal RAM and no Wi-Fi).
// Set to 1 only for a build without Wi-Fi.
#ifndef HD_VOICE_SCRATCH_INTERNAL
#define HD_VOICE_SCRATCH_INTERNAL 0
#endif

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

VoiceService& service() {
    static VoiceService s;
    return s;
}

void VoiceService::allocate() { engine().allocate(HD_VOICE_SCRATCH_INTERNAL); }

void VoiceService::begin() {
    HD_LOG("VOICE", "Voice model %s; encoder scratch %u bytes in %s", tv::kModelName,
           unsigned(sizeof(tv::EncoderScratch)),
           !engine().ready() ? "nowhere (out of memory)" : engine().scratchInternal() ? "internal RAM" : "PSRAM");
    words().begin();
    applyHandsFree();
    requests_ = xQueueCreate(2, sizeof(VoiceRequest));
    events_ = xQueueCreate(4, sizeof(VoiceEvent));
    // Event buffers in PSRAM (internal RAM is short in the full Home Deck build).
    rx_ = static_cast<VoiceEvent*>(heap_caps_malloc(sizeof(VoiceEvent), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    tx_ = static_cast<VoiceEvent*>(heap_caps_malloc(sizeof(VoiceEvent), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    // Stack: measured peak 2,464 B of 8 KB (bench, encoder and printf), so 4.5 KB.
    xTaskCreatePinnedToCore(taskEntry, "hd-voice", 4608, this, 2, &task_, 0);
}

// ------------------------------------------------------------------ UI task

bool VoiceService::startCapture(Capture c, bool afterWake, uint32_t fromChunk) {
    if (active_ || !requests_) return false;
    VoiceRequest r;
    r.op = afterWake ? VoiceRequest::Op::WakeCommand : VoiceRequest::Op::Capture;
    r.fromChunk = fromChunk;
    r.capture = c;
    r.seq = ++seq_;
    if (xQueueSend(requests_, &r, 0) != pdTRUE) return false;
    active_ = true;
    gapMs_ = 0;
    lastLoopMs_ = millis();
    return true;
}

bool VoiceService::listen() {
    if (words().count() == 0) {
        ui::toast("Teach a word first: Settings > Voice", false);
        printf("[LISTEN] not started: no words taught yet\n");
        return false;
    }
    if (!startCapture(Capture::Listen)) {
        ui::toast("Busy - try again", false);
        printf("[LISTEN] not started: busy\n");
        return false;
    }
    listen_ = ListenOutcome();
    listen_.stage = ListenOutcome::Stage::Recording;
    notify(Capture::Listen);
    return true;
}

bool VoiceService::recordTake() {
    if (!startCapture(Capture::Take)) {
        ui::toast("Busy - try again", false);
        return false;
    }
    take_ = TakeResult();
    take_.stage = TakeResult::Stage::Recording;
    notify(Capture::Take);
    return true;
}

void VoiceService::notify(Capture c) {
    AppEvent e;
    e.kind = EventKind::Voice;
    e.index = uint8_t(c);
    ui::onEvent(e);
}

void VoiceService::loop(uint32_t now) {
    if (active_) {
        const uint32_t gap = now - lastLoopMs_;
        if (gap > gapMs_) gapMs_ = gap;
        board().activity(now);  // keep the screen awake while listening
    }
    lastLoopMs_ = now;

    while (events_ && rx_ && xQueueReceive(events_, rx_, 0) == pdTRUE) apply(*rx_);

    if (listen_.cmd == ListenOutcome::Cmd::Sending && now - listen_.sentMs > kCommandTimeoutMs) {
        listen_.cmd = ListenOutcome::Cmd::NoAnswer;
        finishListen();
    }
    // Memory once everything runs: Wi-Fi up for 15 s, the screen and every device session started.
    const bool wifiUp = app().model().wifiUp;
    if (!wifiUp) {
        wifiUpSinceMs_ = 0;
    } else if (!wifiUpSinceMs_) {
        wifiUpSinceMs_ = now ? now : 1;
    } else if (!memoryReported_ && now - wifiUpSinceMs_ > 15000) {
        memoryReported_ = true;
        printMemory("with Wi-Fi, screen and devices running");
    }
}

void VoiceService::apply(const VoiceEvent& e) {
    if (e.kind == VoiceEvent::Kind::WakeCheck) {
        decideWake(e);
        return;
    }
    if (e.seq != seq_) return;
    if (e.kind != VoiceEvent::Kind::Recorded) active_ = false;
    if (e.capture == Capture::Take) {
        take_.peak = e.peak;
        take_.timing = e.timing;
        if (e.kind == VoiceEvent::Kind::Recorded) {
            take_.stage = TakeResult::Stage::Thinking;
        } else if (e.kind == VoiceEvent::Kind::Failed) {
            take_.stage = TakeResult::Stage::Failed;
        } else {
            memcpy(take_.embedding, e.embedding, sizeof(take_.embedding));
            take_.stage = TakeResult::Stage::Done;
        }
        notify(Capture::Take);
        return;
    }
    if (e.kind == VoiceEvent::Kind::Recorded) {
        listen_.stage = ListenOutcome::Stage::Thinking;
        notify(Capture::Listen);
    } else if (e.kind == VoiceEvent::Kind::Failed) {
        listen_.stage = ListenOutcome::Stage::Done;
        copyStr(listen_.decision, "mic-failed");
        copyStr(listen_.error, "The microphone didn't start");
        finishListen();
    } else {
        decide(e);
    }
}

// What Listen does with a fingerprint: tiny-voice's decision, then the word's action.
void VoiceService::decide(const VoiceEvent& e) {
    ListenOutcome& o = listen_;
    o.timing = e.timing;
    o.peak = e.peak;
    o.uiGapMs = gapMs_;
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
    const UiModel& m = app().model();
    const int di = m.indexOf(o.deviceId);
    if (di < 0) {
        copyStr(o.device, "?");
        o.cmd = ListenOutcome::Cmd::NotSent;
        copyStr(o.error, "Its device is no longer in Home Deck");
        finishListen();
        return;
    }
    copyStr(o.device, m.config->devices[di].name);
    DeviceCommand c;
    copyStr(c.deviceId, o.deviceId);
    c.type = o.action == WordAction::Toggle ? CommandType::TogglePower : CommandType::SetPower;
    c.value = o.action == WordAction::On ? 1 : 0;
    o.sentMs = millis();
    o.token = app().sendCommand(c);
    if (!o.token) {
        o.cmd = ListenOutcome::Cmd::NotSent;
        copyStr(o.error, "Busy - try again");
        finishListen();
        return;
    }
    o.cmd = ListenOutcome::Cmd::Sending;
    notify(Capture::Listen);
}

void VoiceService::onEvent(const AppEvent& e) {
    if (e.kind != EventKind::CommandResult || listen_.cmd != ListenOutcome::Cmd::Sending || e.token != listen_.token) return;
    listen_.rttMs = millis() - listen_.sentMs;
    listen_.cmd = e.ok ? ListenOutcome::Cmd::Confirmed : ListenOutcome::Cmd::Failed;
    copyStr(listen_.error, e.text);
    finishListen();
}

// One serial line per Listen, once its outcome is final.
void VoiceService::finishListen() {
    if (wakeGlow_) {  // the command after a wake is done
        board().glowOff();
        wakeGlow_ = false;
    }
    const ListenOutcome& o = listen_;
    char command[64] = "none";
    if (o.recognized) snprintf(command, sizeof(command), "\"%s %s\"", o.device, actionVerb(o.action));
    char margin[16];
    if (words().count() > 1) {
        snprintf(margin, sizeof(margin), "%.3f", o.margin);
    } else {
        snprintf(margin, sizeof(margin), "n/a");  // one word: no runner-up
    }
    char rtt[16] = "-";
    if (o.cmd == ListenOutcome::Cmd::Confirmed || o.cmd == ListenOutcome::Cmd::Failed) {
        snprintf(rtt, sizeof(rtt), "%u", unsigned(o.rttMs));
    }
    printf("[LISTEN] best=\"%s\" score=%.3f margin=%s decision=%s command=%s result=%s rtt_ms=%s%s%s%s | peak=%.3f "
           "record_ms=%u frontend_ms=%.1f encoder_ms=%.1f match_ms=%.2f ui_gap_ms=%u wifi=%s words=%d\n",
           o.word, o.score, margin, o.decision, command, cmdResult(o.cmd), rtt, o.error[0] ? " error=\"" : "",
           o.error, o.error[0] ? "\"" : "", o.peak, unsigned(o.timing.recordMs), o.timing.frontendUs / 1000.0f,
           o.timing.encoderUs / 1000.0f, o.matchUs / 1000.0f, unsigned(o.uiGapMs),
           app().model().wifiUp ? "up" : "down", words().count());
    if (o.cmd == ListenOutcome::Cmd::Confirmed) {
        board().haptic(Haptic::Success);
    } else if (o.cmd != ListenOutcome::Cmd::Failed) {  // a failed command already buzzed (Application)
        board().haptic(Haptic::Error);
    }
    notify(Capture::Listen);
}

void VoiceService::printMemory(const char* when) {
    // "Internal data RAM" is byte-addressable internal RAM: what task stacks, Wi-Fi and the
    // encoder scratch can use. The all-internal figure also counts IRAM, which they can't.
    constexpr uint32_t kData = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const UiModel& m = app().model();
    printf("[MEMORY] %s: internal data RAM free %u B (lowest ever %u B, largest block %u B); all internal incl. "
           "IRAM %u B; PSRAM free %u B; encoder scratch %u B in %s; voice task stack unused %u B; Wi-Fi %s, "
           "%u device(s), %d word(s)\n",
           when, unsigned(heap_caps_get_free_size(kData)), unsigned(heap_caps_get_minimum_free_size(kData)),
           unsigned(heap_caps_get_largest_free_block(kData)), unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
           unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)), unsigned(sizeof(tv::EncoderScratch)),
           engine().scratchInternal() ? "internal RAM" : "PSRAM",
           task_ ? unsigned(uxTaskGetStackHighWaterMark(task_)) : 0u, m.wifiUp ? "up" : "down",
           m.config ? m.config->deviceCount : 0, words().count());
}

void VoiceService::printWords() {
    const UiModel& m = app().model();
    for (int i = 0; i < words().count(); ++i) {
        const Word& w = words().at(i);
        const int di = m.indexOf(w.deviceId);
        printf("  %s  %-23s -> %s %s (%u takes)\n", w.id, w.name, di >= 0 ? m.config->devices[di].name : w.deviceId,
               actionVerb(w.action), w.takes);
    }
    printf("%d word(s); threshold %.3f, margin %.3f; file: %s\n", words().count(), words().threshold(),
           words().margin(), words().loadStatus());
}

bool VoiceService::handleSerial(const char* line) {
    char word[12] = {};
    sscanf(line, "%11s", word);
    if (!strcmp(word, "listen")) {
        ui::showVoiceListen();
        listen();
    } else if (!strcmp(word, "words")) {
        printWords();
    } else if (!strcmp(word, "bench")) {
        VoiceRequest r;
        r.op = VoiceRequest::Op::Bench;
        if (xQueueSend(requests_, &r, 0) != pdTRUE) printf("[BENCH] busy, try again\n");
    } else if (!strcmp(word, "mem")) {
        printMemory("now");
    } else if (!strcmp(word, "wake")) {
        const WakeStats& s = wake_;
        printf("[WAKE] hands-free %s, wake word %s%s%s, strictness %.2f; since on: %u checks, %u wakes, model busy "
               "%.1f%% of one core over %lu s\n",
               listeningForWake() ? "listening" : "off", words().hasWake() ? "\"" : "",
               words().hasWake() ? words().wake().name : "not taught", words().hasWake() ? "\"" : "",
               words().wakeThreshold(), unsigned(s.checks), unsigned(s.wakes), s.busyPercent(millis()),
               (unsigned long)(s.sinceMs ? (millis() - s.sinceMs) / 1000 : 0));
    } else if (!strcmp(word, "voice")) {
        printf("voice commands (plain text): listen | words | wake | bench | mem. Screens: {\"cmd\":\"ui.screenshot\"}, "
               "{\"cmd\":\"ui.tap\",\"x\":160,\"y\":120}\n");
    } else {
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ voice task

void VoiceService::taskEntry(void* arg) { static_cast<VoiceService*>(arg)->taskLoop(); }

void VoiceService::onFrame(float peak, void* ctx) {
    auto* s = static_cast<VoiceService*>(ctx);
    if (s->activity_.push(peak)) {
        s->burst_ = true;
        s->burstFrames_ = s->activity_.burstFrames();
    }
}

void VoiceService::taskLoop() {
    engine().startMic();
    VoiceEvent& ev = *tx_;
    for (;;) {
        const bool wantStream = streamWanted_.load();
        VoiceRequest r;
        if (xQueueReceive(requests_, &r, pdMS_TO_TICKS(wantStream ? 20 : 200)) != pdTRUE) {
            // Nothing asked for: hands-free listens for the wake word in the meantime.
            if (!wantStream) {
                if (engine().streaming()) engine().streamStop();
                continue;
            }
            if (!engine().streaming()) {
                activity_.reset();
                if (!engine().ready() || !engine().streamStart()) {
                    engine().streamStop();
                    vTaskDelay(pdMS_TO_TICKS(1000));
                    continue;
                }
            }
            burst_ = false;
            if (!engine().streamPoll(onFrame, this)) {
                engine().streamStop();
                continue;
            }
            if (!burst_) continue;
            // A wake-word-sized burst just ended; the newest 1.5 s holds it. Same steps as Listen.
            ev = VoiceEvent();
            ev.kind = VoiceEvent::Kind::WakeCheck;
            ev.capture = Capture::Wake;
            ev.burstMs = uint32_t(burstFrames_) * 20;
            ev.streamChunk = engine().streamChunks();  // the command after a wake starts here
            engine().takeRecent();
            ev.peak = engine().peak();
            engine().embed(ev.embedding, ev.timing);
            activity_.reset();  // what was heard while encoding isn't continuous with the rest
            xQueueSend(events_, &ev, pdMS_TO_TICKS(50));
            continue;
        }
        ev = VoiceEvent();
        ev.capture = r.capture;
        ev.seq = r.seq;
        // After a wake the stream keeps running and the command comes from it, from the moment the
        // wake word ended: no restart gap. Everything else needs the microphone to itself.
        const bool fromStream = r.op == VoiceRequest::Op::WakeCommand && engine().streaming();
        if (!fromStream && engine().streaming()) engine().streamStop();
        if (r.op == VoiceRequest::Op::Bench) {
            bench();
            continue;
        }
        const bool recorded = engine().ready() &&
                              (fromStream ? engine().takeFromStream(r.fromChunk, kWakeCommandChunks, ev.timing.recordMs)
                                          : engine().record(ev.timing.recordMs));
        if (fromStream) activity_.reset();
        if (!recorded) {
            ev.kind = VoiceEvent::Kind::Failed;
            xQueueSend(events_, &ev, pdMS_TO_TICKS(200));
            continue;
        }
        ev.peak = engine().peak();
        ev.kind = VoiceEvent::Kind::Recorded;
        xQueueSend(events_, &ev, pdMS_TO_TICKS(200));
        engine().embed(ev.embedding, ev.timing);
        ev.kind = VoiceEvent::Kind::Embedded;
        xQueueSend(events_, &ev, pdMS_TO_TICKS(200));
    }
}

// `bench`: tiny-voice's synthetic clip, here with Wi-Fi, the screen and the device sessions running.
void VoiceService::bench() {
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

}  // namespace voice
}  // namespace hd

namespace hd {
namespace voice {

// ---------------------------------------------------------------- hands-free (UI task)

float WakeStats::busyPercent(uint32_t nowMs) const {
    const uint32_t elapsed = nowMs - sinceMs;
    return elapsed ? float(busyUs) / (float(elapsed) * 1000.0f) * 100.0f : 0.0f;
}

void VoiceService::applyHandsFree() {
    const bool on = words().handsFree() && words().hasWake();
    if (on && !handsFreeOn_) {
        wake_ = WakeStats();
        wake_.sinceMs = millis();
    }
    handsFreeOn_ = on;
    streamWanted_ = on && wakeBlock_ <= 0;
    notify(Capture::Wake);
}

// A speech burst's fingerprint: wake only if it matches the wake word at the chosen strictness,
// and sounds more like the wake word than like any command (by tiny-voice's margin).
void VoiceService::decideWake(const VoiceEvent& e) {
    if (!handsFreeOn_ || !words().hasWake()) return;
    const uint32_t now = millis();
    WakeStats& s = wake_;
    ++s.checks;
    s.busyUs += e.timing.frontendUs + e.timing.encoderUs;
    const float score = tv::dot(e.embedding, words().wake().prototype);
    int best = -1;
    float bestScore = -2.0f;
    for (int i = 0; i < words().count(); ++i) {
        const float c = tv::dot(e.embedding, words().at(i).prototype);
        if (c > bestScore) {
            bestScore = c;
            best = i;
        }
    }
    const float needs = words().wakeThreshold();
    bool woke = false;
    if (score < needs) {
        copyStr(s.lastDecision, "ignored");
    } else if (best >= 0 && score - bestScore < words().margin()) {
        copyStr(s.lastDecision, "ignored: sounds like a command");
    } else if (active_ || wakeBlock_ > 0) {
        copyStr(s.lastDecision, "ignored: busy");
    } else {
        copyStr(s.lastDecision, "woke");
        woke = true;
        ++s.wakes;
    }
    s.lastScore = score;
    s.lastMs = now;
    printf("[WAKE] score=%.3f needs=%.2f closest_command=\"%s\" %.3f decision=%s | burst_ms=%u peak=%.3f "
           "frontend_ms=%.1f encoder_ms=%.1f checks=%u wakes=%u model_busy=%.1f%%\n",
           score, needs, best >= 0 ? words().at(best).name : "", best >= 0 ? bestScore : 0.0f, s.lastDecision,
           unsigned(e.burstMs), e.peak, e.timing.frontendUs / 1000.0f, e.timing.encoderUs / 1000.0f,
           unsigned(s.checks), unsigned(s.wakes), s.busyPercent(now));
    notify(Capture::Wake);
    if (!woke) return;
    board().activity(now);  // wakes the screen too
    board().haptic(Haptic::Wake);
    board().glow(0xEA, 0xC9, 0x8D, 4000);  // amber like the mic, until the command is handled
    wakeGlow_ = true;
    ui::showVoiceListen();
    listenAfterWake(e.streamChunk);
}

}  // namespace voice
}  // namespace hd

namespace hd {
namespace voice {

// After a wake: the same Listen, but its audio comes from the running stream (2.5 s from the
// moment the wake word ended), so nothing said straight after the buzz is lost.
void VoiceService::listenAfterWake(uint32_t fromChunk) {
    if (words().count() == 0) {
        ui::toast("Teach a word first: Settings > Voice", false);
        return;
    }
    if (!startCapture(Capture::Listen, true, fromChunk)) {
        printf("[LISTEN] not started after the wake: busy\n");
        return;
    }
    listen_ = ListenOutcome();
    listen_.stage = ListenOutcome::Stage::Recording;
    notify(Capture::Listen);
}

}  // namespace voice
}  // namespace hd
