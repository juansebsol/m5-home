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

#include "app/AppMessages.h"
#include "voice/VoiceEngine.h"
#include "voice/WordCodec.h"

namespace hd {
namespace voice {

enum class Capture : uint8_t { Listen, Take };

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
    bool handleSerial(const char* line);
    void printMemory(const char* when);

private:
    struct VoiceRequest {
        enum class Op : uint8_t { Capture, Bench } op = Op::Capture;
        Capture capture = Capture::Listen;
        uint32_t seq = 0;
    };
    struct VoiceEvent {
        enum class Kind : uint8_t { Recorded, Embedded, Failed } kind = Kind::Failed;
        Capture capture = Capture::Listen;
        uint32_t seq = 0;
        float peak = 0;
        CaptureTiming timing;
        float embedding[kDim] = {};
    };

    static void taskEntry(void* arg);
    void taskLoop();
    void bench();
    bool startCapture(Capture c);
    void apply(const VoiceEvent& e);
    void decide(const VoiceEvent& e);
    void finishListen();
    void notify(Capture c);
    void printWords();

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
};

VoiceService& service();

}  // namespace voice
}  // namespace hd
