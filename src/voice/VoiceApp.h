// Home Deck Voice — application wiring and task model.
//
//   UI task (Arduino loop, core 1): touch, LVGL, serial commands, the taught
//     words and every Listen decision. Owns everything the screens show.
//   Network task (core 0, priority 5): Wi-Fi, Tuya discovery, mDNS and all
//     device sessions through Home Deck's DeviceManager, exactly as in Home Deck.
//   Voice task (core 0, priority 2): the microphone and the tiny-voice encoder.
//     Recording (1.5 s) and encoding happen here, so the screen keeps drawing and
//     Wi-Fi keeps running; the network task and the Wi-Fi stack outrank it.
//
// The tasks share nothing but FreeRTOS queues: AppRequest/AppEvent (Home Deck's
// AppMessages.h) to and from the network task, VoiceRequest/VoiceEvent to and
// from the voice task.
#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "app/AppMessages.h"
#include "storage/ConfigCodec.h"
#include "voice/VoiceEngine.h"
#include "voice/WordCodec.h"

namespace hd {
namespace voice {

// What the screens render about Home Deck's devices and Wi-Fi (UI task).
struct VoiceModel {
    AppConfig* config = nullptr;  // PSRAM snapshot of the config Home Deck saved
    DeviceState states[kMaxDevices];
    uint32_t caps[kMaxDevices] = {};
    bool wifiConfigured = false;
    bool wifiUp = false;
    int8_t rssi = 0;
    char ip[16] = {};
    char ssid[33] = {};
    int indexOf(const char* id) const;
    // Devices a word can switch: Shelly or Tuya, with on/off.
    bool switchable(int i) const;
};

enum class Capture : uint8_t { Listen, Take };

struct VoiceEvent {
    enum class Kind : uint8_t { Recorded, Embedded, Failed } kind = Kind::Failed;
    Capture capture = Capture::Listen;
    uint32_t seq = 0;
    float peak = 0;  // whole recording, 0..1 of full scale
    CaptureTiming timing;
    float embedding[kDim] = {};
};

// The last Listen: what was heard and what was done (UI task).
struct ListenOutcome {
    enum class Stage : uint8_t { None, Recording, Thinking, Done };
    enum class Cmd : uint8_t { None, Sending, Confirmed, Failed, NoAnswer, NotSent };
    Stage stage = Stage::None;
    bool heard = false;       // peak above kQuietPeak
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
    uint32_t uiGapMs = 0;  // longest UI loop gap during the capture
    float peak = 0;
};

class VoiceApp {
public:
    void begin();
    void loopUi();

    // ---- UI-task API ----
    VoiceModel& model() { return model_; }
    bool busy() const { return captureActive_; }
    bool listen();      // false (with a toast) when busy or nothing taught
    bool recordTake();  // a teaching take; the result arrives as a VoiceEvent
    const ListenOutcome& lastListen() const { return listen_; }
    uint32_t sendCommand(DeviceCommand cmd);  // token, 0 when the queue is full
    void printMemory(const char* when);
    void printWords();
    void printDevices();
    void runBench();

private:
    struct VoiceRequest {
        enum class Op : uint8_t { Capture, Bench } op = Op::Capture;
        Capture capture = Capture::Listen;
        uint32_t seq = 0;
    };

    static void networkTaskEntry(void* arg);
    static void voiceTaskEntry(void* arg);
    void networkLoop();
    void voiceLoop();
    void bench();
    void post(const AppEvent& e);
    void postVoice(const VoiceEvent& e);
    void applyEvent(const AppEvent& e);
    void applyVoice(const VoiceEvent& e);
    void decide(const VoiceEvent& e);
    void finishListen();
    void refreshModelConfig();
    bool startCapture(Capture c);
    void pollSerial();
    void handleCommand(char* line);

    QueueHandle_t requests_ = nullptr;
    QueueHandle_t events_ = nullptr;
    QueueHandle_t voiceRequests_ = nullptr;
    QueueHandle_t voiceEvents_ = nullptr;
    VoiceModel model_;
    ListenOutcome listen_;
    uint32_t nextToken_ = 1;
    uint32_t captureSeq_ = 0;
    bool captureActive_ = false;
    Capture captureKind_ = Capture::Listen;
    uint32_t lastLoopMs_ = 0;
    uint32_t captureGapMs_ = 0;
    bool memoryReported_ = false;
    uint32_t wifiUpSinceMs_ = 0;
    char serialLine_[96] = {};
    uint8_t serialLen_ = 0;
    volatile uint32_t dropped_ = 0;
};

VoiceApp& app();

}  // namespace voice
}  // namespace hd
