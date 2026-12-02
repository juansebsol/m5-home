// Home Deck — owns every configured device on the network task.
//
// Translates normalised commands through the device profile into protocol
// requests, applies optimistic state for responsiveness, reconciles with the
// device's real reports (and rolls back on failure), feeds discovery results
// into sessions, and executes local scenes with honest partial-failure reports.
#pragma once

#include <cstdint>

#include "app/AppMessages.h"
#include "drivers/tuya/TuyaDiscoveryCodec.h"
#include "drivers/shelly/ShellySession.h"
#include "drivers/tuya/TuyaSession.h"
#include "profiles/Profile.h"
#include "storage/ConfigCodec.h"
#include "storage/Storage.h"

namespace hd {

class DeviceManager : public tuya::TuyaSession::Listener, public shelly::ShellySession::Listener {
public:
    using EventSink = void (*)(const AppEvent& e, void* ctx);
    using HostChanged = void (*)(const char* deviceId, const char* ip, const char* version, void* ctx);

    void setSink(EventSink sink, void* ctx) { sink_ = sink; sinkCtx_ = ctx; }
    void setHostChanged(HostChanged cb, void* ctx) { hostChanged_ = cb; hostCtx_ = ctx; }

    // (Re)builds runtime devices from configuration; keys come from the credential store.
    void load(const AppConfig& cfg);
    void setNetworkUp(bool up);
    void loop(uint32_t nowMs);

    void execute(const DeviceCommand& cmd);
    void runScene(const char* sceneId);
    void onBeacon(const tuya::BeaconInfo& b);
    // A Shelly device was seen on the network (mDNS) at `ip`.
    void onShellySeen(const char* id, const char* ip);
    // Blocking resolver for a Shelly device ID (mDNS); called rarely, on the network task.
    using Resolver = bool (*)(const char* id, char* ipOut, size_t ipLen);
    void setResolver(Resolver r) { resolver_ = r; }
    // Sends one IR signal (the network task owns the IR port).
    using IrSender = bool (*)(const ir::Signal& s, const char*& error);
    void setIrSender(IrSender s) { irSender_ = s; }
    // Returns true when `id` is a Shelly device (its address is then re-resolved now).
    bool resolveShelly(const char* id, bool& found);

    size_t count() const { return count_; }
    void printDiagnostics() const;

    // tuya::TuyaSession::Listener
    void onSessionState(tuya::TuyaSession& s, tuya::TuyaSession::State st) override;
    void onDps(tuya::TuyaSession& s, const tuya::Dps& dps, bool full) override;
    void onRequestDone(tuya::TuyaSession& s, uint32_t token, tuya::TuyaSession::Result r, uint32_t rttMs) override;
    void onUnreachable(tuya::TuyaSession& s) override;

    // shelly::ShellySession::Listener
    void onShellyStatus(shelly::ShellySession& s, const shelly::Status& st) override;
    void onShellyDone(shelly::ShellySession& s, uint32_t token, bool ok, uint32_t rttMs) override;
    void onShellyLink(shelly::ShellySession& s) override;

private:
    struct Runtime {
        DeviceConfig cfg;
        const profiles::IProfile* profile = nullptr;
        tuya::TuyaSession session;
        shelly::ShellySession shelly;
        bool isShelly = false;
        bool isIr = false;
        IrButton* irButtons = nullptr;  // PSRAM, kMaxIrButtons, IR remotes only
        int irCount = 0;
        uint32_t lastResolveMs = 0;
        DeviceState state;      // what the UI shows (optimistic)
        DeviceState confirmed;  // last state reported by the device
        bool hasKey = false;
        bool everOnline = false;
        char problem[40] = {};  // configuration problem preventing connection
    };
    struct PendingToken {
        uint32_t token = 0;
        uint8_t device = 0;
        uint32_t issuedMs = 0;
    };
    struct SceneRun {
        bool active = false;
        char name[kNameLen] = {};
        uint32_t startedMs = 0;
        uint16_t issued = 0, ok = 0, failed = 0;
        char failedNames[48] = {};
    };

    int indexOf(const char* id) const;
    void emitState(uint8_t i);
    void emit(const AppEvent& e) { if (sink_) sink_(e, sinkCtx_); }
    void recomputeConnection(uint8_t i);
    bool issue(uint8_t i, const DeviceCommand& cmd);
    void sceneCommand(uint8_t i, CommandType t, int32_t value, uint16_t hue = 0, uint8_t sat = 0);
    void finishSceneIfDone(uint32_t nowMs, bool force);
    void trackToken(uint32_t token, uint8_t device);
    void commandDone(uint8_t i, uint32_t token, bool ok, const char* error, uint32_t rttMs);
    void enableLink(Runtime& r);
    void disableLink(Runtime& r);
    void updateHost(uint8_t i, const char* ip);
    int takeToken(uint32_t token);

    Runtime* devices_[kMaxDevices] = {};
    size_t count_ = 0;
    bool networkUp_ = false;
    uint32_t nowMs_ = 0;
    PendingToken pending_[24];
    SceneRun scene_;
    uint32_t sceneTokenSeq_ = 1;
    AppConfig* cfg_ = nullptr;  // copy for scenes (PSRAM)

    EventSink sink_ = nullptr;
    void* sinkCtx_ = nullptr;
    HostChanged hostChanged_ = nullptr;
    Resolver resolver_ = nullptr;
    IrSender irSender_ = nullptr;
    bool issueIr(uint8_t i, const DeviceCommand& cmd);
    void* hostCtx_ = nullptr;
};

}  // namespace hd
