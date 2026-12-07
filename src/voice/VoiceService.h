// Home Deck Voice — the voice service inside Home Deck (voice build only, HD_VOICE=1).
//
// Adds a third task to Home Deck's two (see app/Application.h):
//   Voice task (core 0, priority 2): the microphone and the tiny-voice encoder.
//     Recording (1.5 s) and encoding happen here, so the screen keeps drawing
//     and Wi-Fi keeps running; the network task and the Wi-Fi stack outrank it.
// Everything else runs on the UI task: the taught words, every Listen decision,
// and the device command, sent through Application::sendCommand like any tap.
// The voice task and the UI task share nothing but two FreeRTOS queues.
//
// Screens hear about changes through an AppEvent of kind EventKind::Voice
// (index = the Capture), then read lastListen() / lastTake().
#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <atomic>

#include "app/AppMessages.h"
#include "voice/VoiceActivity.h"
#include "voice/VoiceEngine.h"
#include "voice/WordCodec.h"

namespace hd {
namespace voice {

// Also the index of an EventKind::Voice app event: what changed.
enum class Capture : uint8_t { Listen, Take, Wake };

// Hands-free, since it was last turned on (UI task).
struct WakeStats {
    uint32_t sinceMs = 0;   // when it started listening for the wake word
    uint32_t checks = 0;    // speech bursts the model compared with the wake word
    uint32_t wakes = 0;
    uint64_t busyUs = 0;    // model time spent on those checks
    float lastScore = 0;
    char lastDecision[40] = {};
    uint32_t lastMs = 0;
    float busyPercent(uint32_t nowMs) const;  // of one CPU core
};

// The last Listen: what was heard and what was done.
struct ListenOutcome {
    enum class Stage : uint8_t { None, Recording, Thinking, Done };
    enum class Cmd : uint8_t { None, Sending, Confirmed, Failed, NoAnswer, NotSent };
    Stage stage = Stage::None;
    bool heard = false;  // peak at or above kQuietPeak
    bool recognized = false;
    char word[kWordNameLen] = {};  // recognised word, or the closest one when not sure
    char wordId[kWordIdLen] = {};
    char device[kNameLen] = {};
    char deviceId[kIdLen] = {};
    WordAction action = WordAction::Toggle;
    float score = 0, margin = 0;
    const char* reason = "";  // tiny-voice's reason, or "too-quiet"
    char decision[32] = {};   // recognized | not-sure(<reason>) | not-heard | mic-failed
    Cmd cmd = Cmd::None;
    uint32_t token = 0;
    uint32_t sentMs = 0;
    uint32_t rttMs = 0;
    char error[56] = {};
    CaptureTiming timing;
    uint32_t matchUs = 0;
    uint32_t uiGapMs = 0;  // longest UI loop gap while recording and encoding
    float peak = 0;
};

// The last teaching take (the Teach screen keeps the takes themselves).
struct TakeResult {
    enum class Stage : uint8_t { Idle, Recording, Thinking, Done, Failed };
    Stage stage = Stage::Idle;
    float peak = 0;
    CaptureTiming timing;
    float embedding[kDim] = {};
};

class VoiceService {
public:
    void allocate();  // first thing at boot: encoder scratch + recording buffer
    void begin();     // after configService().begin(): words, queues, voice task
    void loop(uint32_t nowMs);          // UI task, every loop
    void onEvent(const AppEvent& e);    // UI task: device command results

    bool busy() const { return active_; }
    bool listen();      // false (with a toast) when busy or nothing is taught
    bool recordTake();  // a teaching take; lastTake() once an EventKind::Voice arrives
    const ListenOutcome& lastListen() const { return listen_; }
    const TakeResult& lastTake() const { return take_; }

    // Plain-text USB commands (listen, words, bench, mem, voice). True when handled.
    // Hands-free: listens for the wake word when words() says it is on and one is taught.
    void applyHandsFree();
    bool listeningForWake() const { return handsFreeOn_; }
    const WakeStats& wakeStats() const { return wake_; }
    // Screens where a wake would get in the way (teaching, renaming) hold this; the microphone
    // stream pauses meanwhile, so a take never waits for a wake check to finish.
    void blockWake(bool block) {
        wakeBlock_ += block ? 1 : -1;
        streamWanted_ = handsFreeOn_ && wakeBlock_ <= 0;
    }

    bool handleSerial(const char* line);
    void printMemory(const char* when);

private:
    struct VoiceRequest {
        // WakeCommand: the command after a wake, taken from the running stream from `fromChunk` on.
        enum class Op : uint8_t { Capture, Bench, WakeCommand } op = Op::Capture;
        uint32_t fromChunk = 0;
        Capture capture = Capture::Listen;
        uint32_t seq = 0;
    };
    struct VoiceEvent {
        enum class Kind : uint8_t { Recorded, Embedded, Failed, WakeCheck } kind = Kind::Failed;
        Capture capture = Capture::Listen;
        uint32_t seq = 0;
        float peak = 0;
        CaptureTiming timing;
        uint32_t burstMs = 0;  // WakeCheck: how long the speech burst was
        uint32_t streamChunk = 0;  // WakeCheck: stream position when the burst ended
        float embedding[kDim] = {};
    };

    static void taskEntry(void* arg);
    void taskLoop();
    void bench();
    bool startCapture(Capture c, bool afterWake = false, uint32_t fromChunk = 0);
    void listenAfterWake(uint32_t fromChunk);
    void apply(const VoiceEvent& e);
    void decide(const VoiceEvent& e);
    void finishListen();
    void notify(Capture c);
    void printWords();
    void decideWake(const VoiceEvent& e);
    static void onFrame(float peak, void* ctx);

    QueueHandle_t requests_ = nullptr;
    QueueHandle_t events_ = nullptr;
    VoiceEvent* rx_ = nullptr;  // PSRAM: UI task side
    VoiceEvent* tx_ = nullptr;  // PSRAM: voice task side
    TaskHandle_t task_ = nullptr;
    ListenOutcome listen_;
    TakeResult take_;
    uint32_t seq_ = 0;
    bool active_ = false;
    uint32_t lastLoopMs_ = 0;
    uint32_t gapMs_ = 0;
    uint32_t wifiUpSinceMs_ = 0;
    bool memoryReported_ = false;
    std::atomic<bool> streamWanted_{false};
    VoiceActivity activity_;  // voice task
    bool burst_ = false;      // voice task: a wake-word-sized burst just ended
    int burstFrames_ = 0;
    WakeStats wake_;          // UI task
    int wakeBlock_ = 0;
    bool handsFreeOn_ = false;  // UI task: on, and a wake word is taught
    bool wakeGlow_ = false;     // LED bar lit by a wake, until its Listen ends
};

VoiceService& service();

}  // namespace voice
}  // namespace hd
