#include "devices/DeviceManager.h"

#include <Arduino.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <ctime>
#include <new>

#include "core/Log.h"
#include "storage/Storage.h"

namespace hd {

using tuya::TuyaSession;

namespace {

uint32_t unixClock() { return uint32_t(time(nullptr)); }

template <typename T>
T* psramNew() {
    void* mem = heap_caps_malloc(sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) mem = malloc(sizeof(T));
    return mem ? new (mem) T() : nullptr;
}

template <typename T>
void psramDelete(T* p) {
    if (!p) return;
    p->~T();
    free(p);  // heap_caps memory is released with free()
}

const char* resultText(TuyaSession::Result r) {
    switch (r) {
        case TuyaSession::Result::Ok: return "";
        case TuyaSession::Result::Timeout: return "Device did not respond";
        case TuyaSession::Result::Offline: return "Device is offline";
        case TuyaSession::Result::AuthError: return "Rejected - check local key";
        case TuyaSession::Result::Rejected: return "Device rejected the command";
        case TuyaSession::Result::Unsupported: return "Not supported";
    }
    return "Failed";
}

}  // namespace

int DeviceManager::indexOf(const char* id) const {
    for (size_t i = 0; i < count_; ++i) {
        if (!strcmp(devices_[i]->cfg.id, id)) return int(i);
    }
    return -1;
}

void DeviceManager::load(const AppConfig& cfg) {
    for (size_t i = 0; i < count_; ++i) {
        disableLink(*devices_[i]);
        free(devices_[i]->irButtons);
        psramDelete(devices_[i]);
        devices_[i] = nullptr;
    }
    count_ = 0;
    if (!cfg_) cfg_ = psramNew<AppConfig>();
    *cfg_ = cfg;

    for (uint8_t i = 0; i < cfg.deviceCount && count_ < kMaxDevices; ++i) {
        Runtime* r = psramNew<Runtime>();
        if (!r) break;
        r->cfg = cfg.devices[i];
        r->profile = profiles::findProfile(r->cfg.profile);
        if (r->cfg.driver == DriverType::IR) {
            r->isIr = true;
            r->irButtons = static_cast<IrButton*>(
                heap_caps_calloc(kMaxIrButtons, sizeof(IrButton), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (r->irButtons) r->irCount = IrStore::loadButtons(r->cfg.id, r->irButtons, kMaxIrButtons);
            r->state.connection = ConnectionState::Online;  // IR needs no network
            r->state.known = true;
            r->confirmed = r->state;
            devices_[count_++] = r;
            HD_LOG("DEVICE", "Loaded %s (IR remote, %d button(s))", r->cfg.name, r->irCount);
            continue;
        }
        if (r->cfg.driver == DriverType::Shelly) {
            r->isShelly = true;
            if (!r->profile) copyStr(r->problem, "Unknown device profile");
            r->shelly.setListener(this);
            r->shelly.setUserData(int(count_));
            r->shelly.configure(r->cfg.host, uint8_t(atoi(r->cfg.protocolVersion)), 0);
            r->state.connection = r->problem[0] ? ConnectionState::Error : ConnectionState::Connecting;
            copyStr(r->state.lastError, r->problem);
            r->confirmed = r->state;
            devices_[count_++] = r;
            HD_LOG("DEVICE", "Loaded %s (Shelly gen %s, %s)%s%s", r->cfg.name, r->cfg.protocolVersion,
                   r->cfg.host[0] ? r->cfg.host : "address unknown", r->problem[0] ? " - " : "", r->problem);
            if (networkUp_ && !r->problem[0]) enableLink(*r);
            continue;
        }
        const tuya::Version v = tuya::parseVersion(r->cfg.protocolVersion);
        uint8_t key[16] = {};
        r->hasKey = CredentialStore::getKey(r->cfg.credentialRef, r->cfg.id, key);

        if (!r->profile) {
            copyStr(r->problem, "Unknown device profile");
        } else if (!r->hasKey) {
            copyStr(r->problem, "No local key provisioned");
        } else if (v == tuya::Version::Unknown) {
            copyStr(r->problem, "Waiting for discovery");
        } else if (!tuya::versionSupported(v)) {
            snprintf(r->problem, sizeof(r->problem), "Protocol %s not supported", r->cfg.protocolVersion);
        }
        r->session.setListener(this);
        r->session.setClock(unixClock);
        r->session.setUserData(int(count_));
        r->session.configure(r->cfg.id, r->cfg.host, r->cfg.port, v, key);
        memset(key, 0, sizeof(key));

        r->state.connection = r->problem[0] ? ConnectionState::Error : ConnectionState::Connecting;
        copyStr(r->state.lastError, r->problem);
        r->confirmed = r->state;
        devices_[count_++] = r;
        HD_LOG("DEVICE", "Loaded %s (%s, %s, v%s)%s%s", r->cfg.name, r->cfg.id, r->cfg.profile,
               r->cfg.protocolVersion, r->problem[0] ? " - " : "", r->problem);
        if (networkUp_ && !r->problem[0]) r->session.enable();
    }
    HD_LOG("DEVICE", "Loaded %u configured device(s)", unsigned(count_));
    AppEvent e;
    e.kind = EventKind::DevicesLoaded;
    e.value = int32_t(count_);
    emit(e);
    for (size_t i = 0; i < count_; ++i) emitState(uint8_t(i));
}

void DeviceManager::setNetworkUp(bool up) {
    if (up == networkUp_) return;
    networkUp_ = up;
    for (size_t i = 0; i < count_; ++i) {
        Runtime& r = *devices_[i];
        if (up && !r.problem[0]) {
            enableLink(r);
        } else if (!up) {
            disableLink(r);
        }
        recomputeConnection(uint8_t(i));
        emitState(uint8_t(i));
    }
}

void DeviceManager::loop(uint32_t nowMs) {
    nowMs_ = nowMs;
    for (size_t i = 0; i < count_; ++i) {
        Runtime& r = *devices_[i];
        if (!r.isShelly) {
            r.session.loop(nowMs);
            continue;
        }
        r.shelly.loop(nowMs);
        // Shelly addresses come from mDNS; re-resolve when the device stops answering.
        const bool lost = !r.cfg.host[0] || r.shelly.consecutiveFailures() >= 3;
        if (lost && networkUp_ && resolver_ && !r.problem[0] &&
            (!r.lastResolveMs || nowMs - r.lastResolveMs > 60000)) {
            r.lastResolveMs = nowMs ? nowMs : 1;
            char ip[16] = {};
            if (resolver_(r.cfg.id, ip, sizeof(ip)) && ip[0]) updateHost(uint8_t(i), ip);
        }
    }
    finishSceneIfDone(nowMs, false);
    // Defensive: drop tokens that can no longer complete.
    for (PendingToken& p : pending_) {
        if (p.token && nowMs - p.issuedMs > 15000) p.token = 0;
    }
}

void DeviceManager::emitState(uint8_t i) {
    if (i >= count_) return;
    AppEvent e;
    e.kind = EventKind::DeviceState;
    e.index = i;
    copyStr(e.deviceId, devices_[i]->cfg.id);
    e.state = devices_[i]->state;
    emit(e);
}

void DeviceManager::recomputeConnection(uint8_t i) {
    Runtime& r = *devices_[i];
    ConnectionState c;
    if (r.isIr) return;  // always available
    if (r.isShelly) {
        if (r.problem[0]) {
            c = ConnectionState::Error;
        } else if (!networkUp_) {
            c = ConnectionState::Offline;
            copyStr(r.state.lastError, "Wi-Fi disconnected");
        } else if (r.shelly.online()) {
            c = ConnectionState::Online;
            r.everOnline = true;
            r.state.lastError[0] = '\0';
        } else if (!strcmp(r.shelly.lastError(), "Device needs a password")) {
            c = ConnectionState::AuthError;
        } else if (r.shelly.consecutiveFailures() >= 2 || !r.cfg.host[0]) {
            c = ConnectionState::Offline;
        } else {
            c = ConnectionState::Connecting;
        }
        if (c != ConnectionState::Online && c != ConnectionState::Error && r.shelly.lastError()[0]) {
            copyStr(r.state.lastError, r.shelly.lastError());
        }
        r.state.connection = c;
        r.confirmed.connection = c;
        return;
    }
    const TuyaSession::State st = r.session.state();
    if (r.problem[0]) {
        c = ConnectionState::Error;
    } else if (!networkUp_) {
        c = ConnectionState::Offline;
        copyStr(r.state.lastError, "Wi-Fi disconnected");
    } else if (st == TuyaSession::State::Ready) {
        c = ConnectionState::Online;
        r.everOnline = true;
        r.state.lastError[0] = '\0';
    } else if (r.session.authFailed()) {
        c = ConnectionState::AuthError;
    } else if (r.session.consecutiveFailures() >= 2) {
        c = ConnectionState::Offline;
    } else {
        c = ConnectionState::Connecting;
    }
    if (c != ConnectionState::Online && c != ConnectionState::Error && r.session.lastError()[0]) {
        copyStr(r.state.lastError, r.session.lastError());
    }
    r.state.connection = c;
    r.confirmed.connection = c;
}

void DeviceManager::onSessionState(TuyaSession& s, TuyaSession::State st) {
    const int i = s.userData();
    if (i < 0 || size_t(i) >= count_) return;
    const ConnectionState before = devices_[i]->state.connection;
    recomputeConnection(uint8_t(i));
    if (devices_[i]->state.connection != before) {
        HD_LOG("DEVICE", "%s is %s", devices_[i]->cfg.name, toString(devices_[i]->state.connection));
        emitState(uint8_t(i));
    }
    (void)st;
}

void DeviceManager::onDps(TuyaSession& s, const tuya::Dps& dps, bool full) {
    const int i = s.userData();
    if (i < 0 || size_t(i) >= count_) return;
    Runtime& r = *devices_[i];
    const bool firstStatus = !r.confirmed.known;
    r.profile->applyDps(dps, r.cfg.params, r.confirmed);
    bool changed = r.profile->applyDps(dps, r.cfg.params, r.state);
    r.state.lastSeenMs = r.confirmed.lastSeenMs = nowMs_;
    HD_LOGD("TUYA", "%s %s %s", r.cfg.name, full ? "status" : "update", tuya::dpsToJson(dps).c_str());
    if (firstStatus && r.confirmed.known) HD_LOG("DEVICE", "%s state received", r.cfg.name);
    if (changed || full) emitState(uint8_t(i));
}

void DeviceManager::trackToken(uint32_t token, uint8_t device) {
    PendingToken* slot = &pending_[0];
    for (PendingToken& p : pending_) {
        if (!p.token) { slot = &p; break; }
        if (p.issuedMs < slot->issuedMs) slot = &p;
    }
    slot->token = token;
    slot->device = device;
    slot->issuedMs = nowMs_;
}

int DeviceManager::takeToken(uint32_t token) {
    for (PendingToken& p : pending_) {
        if (p.token == token) {
            p.token = 0;
            return p.device;
        }
    }
    return -1;
}

void DeviceManager::onRequestDone(TuyaSession& s, uint32_t token, TuyaSession::Result result, uint32_t rttMs) {
    (void)s;
    if (!token) return;  // internal refresh
    const int d = takeToken(token);
    if (d < 0 || size_t(d) >= count_) return;
    commandDone(uint8_t(d), token, result == TuyaSession::Result::Ok, resultText(result), rttMs);
}

void DeviceManager::commandDone(uint8_t i, uint32_t token, bool ok, const char* error, uint32_t rttMs) {
    Runtime& r = *devices_[i];
    if (r.state.pending) --r.state.pending;
    if (ok) {
        r.state.latencyMs = uint16_t(rttMs > 65535 ? 65535 : rttMs);
        r.state.lastSeenMs = nowMs_;
        HD_LOG("DEVICE", "%s command confirmed in %u ms", r.cfg.name, unsigned(rttMs));
    } else {
        // Roll the optimistic state back to what the device last reported.
        DeviceState keep = r.state;
        r.state = r.confirmed;
        r.state.connection = keep.connection;
        r.state.pending = keep.pending;
        r.state.latencyMs = keep.latencyMs;
        copyStr(r.state.lastError, error);
        if (r.isShelly) {
            r.shelly.queueRefresh();
        } else if (!r.isIr) {
            r.session.queueQuery(0);
        }
        HD_LOG("DEVICE", "%s command failed: %s", r.cfg.name, error);
    }
    emitState(i);

    if (token & kSceneTokenFlag) {
        if (!scene_.active) return;
        if (ok) {
            ++scene_.ok;
        } else {
            ++scene_.failed;
            if (!strstr(scene_.failedNames, r.cfg.name) && strlen(scene_.failedNames) + strlen(r.cfg.name) + 3 < sizeof(scene_.failedNames)) {
                if (scene_.failedNames[0]) strcat(scene_.failedNames, ", ");
                strcat(scene_.failedNames, r.cfg.name);
            }
        }
        finishSceneIfDone(nowMs_, false);
        return;
    }
    AppEvent e;
    e.kind = EventKind::CommandResult;
    e.index = i;
    e.ok = ok;
    e.token = token;
    copyStr(e.deviceId, r.cfg.id);
    if (!ok) snprintf(e.text, sizeof(e.text), "%s: %s", r.cfg.name, error);
    emit(e);
}

void DeviceManager::onUnreachable(TuyaSession& s) {
    HD_LOG("DISCOVERY", "%s unreachable at '%s'; waiting for its next beacon", s.deviceId().c_str(), s.host());
}

bool DeviceManager::issueIr(uint8_t i, const DeviceCommand& cmd) {
    Runtime& r = *devices_[i];
    int button = -1;
    if (cmd.type == CommandType::SendIr) {
        button = cmd.value;
    } else if (cmd.type == CommandType::SetPower || cmd.type == CommandType::TogglePower) {
        for (int k = 0; k < r.irCount; ++k) {
            if (!strcasecmp(r.irButtons[k].name, "Power")) button = k;
        }
    }
    const char* error = nullptr;
    bool ok = false;
    const uint32_t start = millis();
    if (button < 0 || button >= r.irCount) {
        error = cmd.type == CommandType::SendIr ? "Button not found" : "Learn a Power button first";
    } else if (!irSender_) {
        error = "IR not available";
    } else {
        ok = irSender_(r.irButtons[button].signal, error);
        if (!ok && !error) error = "IR transmit failed";
    }
    ++r.state.pending;
    commandDone(i, cmd.token, ok, ok ? "" : error, millis() - start);
    return ok;
}

bool DeviceManager::issue(uint8_t i, const DeviceCommand& cmd) {
    Runtime& r = *devices_[i];
    if (r.isIr) return issueIr(i, cmd);
    const char* error = nullptr;
    tuya::Dps dps;
    if (r.problem[0]) {
        error = r.problem;
    } else if (!networkUp_) {
        error = "Wi-Fi disconnected";
    } else if (!r.profile->buildDps(cmd, r.cfg.params, r.state, dps) || dps.empty()) {
        error = "Not supported by this device";
    } else if (r.isShelly) {
        const tuya::DpValue* out = dps.get(shelly::kDpOutput);
        if (!out || out->type != tuya::DpValue::Type::Bool) {
            error = "Not supported by this device";
        } else if (!r.cfg.host[0]) {
            error = "Looking for the device on the network";
        } else if (!r.shelly.queueSet(out->b, cmd.token)) {
            error = "Device busy, try again";
        }
    } else if (!r.session.queueControl(dps, cmd.token)) {
        error = "Device busy, try again";
    }
    if (error) {
        // Report synchronously through the same path as asynchronous failures.
        if (cmd.token & kSceneTokenFlag) {
            ++scene_.failed;
            if (!strstr(scene_.failedNames, r.cfg.name) && strlen(scene_.failedNames) + strlen(r.cfg.name) + 3 < sizeof(scene_.failedNames)) {
                if (scene_.failedNames[0]) strcat(scene_.failedNames, ", ");
                strcat(scene_.failedNames, r.cfg.name);
            }
        } else {
            AppEvent e;
            e.kind = EventKind::CommandResult;
            e.index = i;
            e.token = cmd.token;
            copyStr(e.deviceId, r.cfg.id);
            snprintf(e.text, sizeof(e.text), "%s: %s", r.cfg.name, error);
            emit(e);
        }
        return false;
    }
    if (cmd.token) trackToken(cmd.token, i);
    r.profile->applyDps(dps, r.cfg.params, r.state);  // optimistic
    ++r.state.pending;
    emitState(i);
    return true;
}

void DeviceManager::execute(const DeviceCommand& cmd) {
    const int i = indexOf(cmd.deviceId);
    if (i < 0) {
        AppEvent e;
        e.kind = EventKind::CommandResult;
        e.token = cmd.token;
        copyStr(e.text, "Unknown device");
        emit(e);
        return;
    }
    if (cmd.type == CommandType::Refresh) {
        if (devices_[i]->isIr) return;
        if (devices_[i]->isShelly) {
            devices_[i]->shelly.queueRefresh();
        } else {
            devices_[i]->session.queueQuery(0);
        }
        return;
    }
    issue(uint8_t(i), cmd);
}

void DeviceManager::sceneCommand(uint8_t i, CommandType t, int32_t value, uint16_t hue, uint8_t sat) {
    DeviceCommand c;
    copyStr(c.deviceId, devices_[i]->cfg.id);
    c.type = t;
    c.value = value;
    c.hue = hue;
    c.saturation = sat;
    c.token = kSceneTokenFlag | (sceneTokenSeq_++ & 0x7FFFFFFFu);
    ++scene_.issued;
    issue(i, c);
}

void DeviceManager::runScene(const char* id) {
    if (scene_.active) {
        AppEvent e;
        e.kind = EventKind::SceneResult;
        copyStr(e.text, "Another scene is still running");
        emit(e);
        return;
    }
    scene_ = SceneRun();
    scene_.active = true;
    scene_.startedMs = nowMs_;

    if (!strcmp(id, "all-off")) {
        copyStr(scene_.name, "All off");
        // Lights and fans only: plugs often power things that must stay on (freezers, computers).
        for (size_t i = 0; i < count_; ++i) {
            const DeviceType t = devices_[i]->cfg.type;
            if ((t == DeviceType::Light || t == DeviceType::Fan) && devices_[i]->profile &&
                (devices_[i]->profile->capabilities(devices_[i]->cfg.params) & cap::Power)) {
                sceneCommand(uint8_t(i), CommandType::SetPower, 0);
            }
        }
    } else if (!strcmp(id, "all-lights-on")) {
        copyStr(scene_.name, "Lights on");
        for (size_t i = 0; i < count_; ++i) {
            if (devices_[i]->profile && devices_[i]->profile->deviceType() == DeviceType::Light) {
                sceneCommand(uint8_t(i), CommandType::SetPower, 1);
            }
        }
    } else {
        const Scene* sc = nullptr;
        for (uint8_t k = 0; cfg_ && k < cfg_->sceneCount; ++k) {
            if (!strcmp(cfg_->scenes[k].id, id)) sc = &cfg_->scenes[k];
        }
        if (!sc) {
            scene_.active = false;
            AppEvent e;
            e.kind = EventKind::SceneResult;
            copyStr(e.text, "Scene not found");
            emit(e);
            return;
        }
        copyStr(scene_.name, sc->name);
        for (uint8_t a = 0; a < sc->actionCount; ++a) {
            const SceneAction& act = sc->actions[a];
            const int i = indexOf(act.deviceId);
            if (i < 0) {
                ++scene_.issued;
                ++scene_.failed;
                continue;
            }
            const uint8_t d = uint8_t(i);
            if (act.power == 0) {
                sceneCommand(d, CommandType::SetPower, 0);
                continue;
            }
            if (act.power == 1) sceneCommand(d, CommandType::SetPower, 1);
            if (act.hue >= 0) {
                sceneCommand(d, CommandType::SetColor, act.brightness >= 0 ? act.brightness : 0, uint16_t(act.hue),
                             uint8_t(act.saturation >= 0 ? act.saturation : 100));
            } else {
                if (act.colorTemp >= 0) sceneCommand(d, CommandType::SetColorTemp, act.colorTemp);
                if (act.brightness >= 0) sceneCommand(d, CommandType::SetBrightness, act.brightness);
            }
            if (act.fanSpeed >= 0) sceneCommand(d, CommandType::SetFanSpeed, act.fanSpeed);
            if (act.oscillation >= 0) sceneCommand(d, CommandType::SetOscillation, act.oscillation);
        }
    }
    HD_LOG("DEVICE", "Scene '%s' started (%u action(s))", scene_.name, scene_.issued);
    finishSceneIfDone(nowMs_, false);
}

void DeviceManager::finishSceneIfDone(uint32_t nowMs, bool force) {
    if (!scene_.active) return;
    const bool done = scene_.ok + scene_.failed >= scene_.issued;
    const bool expired = nowMs - scene_.startedMs > 12000;
    if (!done && !expired && !force) return;
    if (!done) scene_.failed = uint16_t(scene_.issued - scene_.ok);
    AppEvent e;
    e.kind = EventKind::SceneResult;
    e.ok = scene_.failed == 0 && scene_.issued > 0;
    if (scene_.issued == 0) {
        snprintf(e.text, sizeof(e.text), "%s: no devices to control", scene_.name);
    } else if (scene_.failed == 0) {
        snprintf(e.text, sizeof(e.text), "%s done", scene_.name);
    } else {
        snprintf(e.text, sizeof(e.text), "%s: %u of %u failed%s%s", scene_.name, scene_.failed, scene_.issued,
                 scene_.failedNames[0] ? " - " : "", scene_.failedNames);
    }
    HD_LOG("DEVICE", "Scene result: %s", e.text);
    scene_.active = false;
    emit(e);
}

void DeviceManager::onBeacon(const tuya::BeaconInfo& b) {
    const int i = indexOf(b.gwId);
    if (i < 0) return;
    Runtime& r = *devices_[i];
    bool persist = false;

    const tuya::Version bv = tuya::parseVersion(b.version);
    const tuya::Version cv = tuya::parseVersion(r.cfg.protocolVersion);
    if (bv != tuya::Version::Unknown && bv != cv) {
        if (tuya::versionSupported(bv) && (cv == tuya::Version::Unknown || uint8_t(bv) > uint8_t(cv))) {
            HD_LOG("DISCOVERY", "%s reports protocol %s (configured '%s'); updating", r.cfg.name, b.version,
                   r.cfg.protocolVersion);
            copyStr(r.cfg.protocolVersion, b.version);
            uint8_t key[16];
            if (CredentialStore::getKey(r.cfg.credentialRef, r.cfg.id, key)) {
                r.session.configure(r.cfg.id, b.ip[0] ? b.ip : r.cfg.host, r.cfg.port, bv, key);
                if (!strcmp(r.problem, "Waiting for discovery")) r.problem[0] = '\0';
                if (networkUp_ && !r.problem[0]) r.session.enable();
            }
            memset(key, 0, sizeof(key));
            persist = true;
        } else {
            static uint32_t lastWarn = 0;
            if (nowMs_ - lastWarn > 60000) {
                HD_LOG("DISCOVERY", "%s beacon says protocol %s but %s is configured; not changing", r.cfg.name,
                       b.version, r.cfg.protocolVersion);
                lastWarn = nowMs_;
            }
        }
    }
    if (b.ip[0] && strcmp(r.cfg.host, b.ip) != 0) {
        HD_LOG("DISCOVERY", "%s found at %s (was '%s')", r.cfg.name, b.ip, r.cfg.host);
        copyStr(r.cfg.host, b.ip);
        r.session.setHost(b.ip);
        persist = true;
    }
    if (persist) {
        recomputeConnection(uint8_t(i));
        emitState(uint8_t(i));
        if (hostChanged_) hostChanged_(r.cfg.id, r.cfg.host, r.cfg.protocolVersion, hostCtx_);
    }
}

void DeviceManager::enableLink(Runtime& r) {
    if (r.isShelly) {
        r.shelly.enable();
    } else {
        r.session.enable();
    }
}

void DeviceManager::disableLink(Runtime& r) {
    if (r.isShelly) {
        r.shelly.disable();
    } else {
        r.session.disable();
    }
}

void DeviceManager::updateHost(uint8_t i, const char* ip) {
    Runtime& r = *devices_[i];
    if (!ip || !ip[0] || !strcmp(r.cfg.host, ip)) return;
    HD_LOG("DISCOVERY", "%s found at %s (was '%s')", r.cfg.name, ip, r.cfg.host);
    copyStr(r.cfg.host, ip);
    if (r.isShelly) {
        r.shelly.setHost(ip);
    } else {
        r.session.setHost(ip);
    }
    recomputeConnection(i);
    emitState(i);
    if (hostChanged_) hostChanged_(r.cfg.id, r.cfg.host, r.cfg.protocolVersion, hostCtx_);
}

bool DeviceManager::resolveShelly(const char* id, bool& found) {
    found = false;
    const int i = indexOf(id);
    if (i < 0 || !devices_[i]->isShelly) return false;
    char ip[16] = {};
    if (resolver_ && resolver_(id, ip, sizeof(ip)) && ip[0]) {
        found = true;
        devices_[i]->lastResolveMs = nowMs_ ? nowMs_ : 1;
        updateHost(uint8_t(i), ip);
        devices_[i]->shelly.queueRefresh();
    }
    return true;
}

void DeviceManager::onShellySeen(const char* id, const char* ip) {
    const int i = indexOf(id);
    if (i >= 0 && devices_[i]->isShelly) updateHost(uint8_t(i), ip);
}

void DeviceManager::onShellyStatus(shelly::ShellySession& s, const shelly::Status& st) {
    const int i = s.userData();
    if (i < 0 || size_t(i) >= count_) return;
    Runtime& r = *devices_[i];
    tuya::Dps dps;
    shelly::toDps(st, dps);
    const bool firstStatus = !r.confirmed.known;
    r.profile->applyDps(dps, r.cfg.params, r.confirmed);
    // While a command is in flight, keep the optimistic output but take fresh meter readings.
    if (r.state.pending) dps.set(shelly::kDpOutput, tuya::DpValue::boolean(r.state.power));
    const bool changed = r.profile->applyDps(dps, r.cfg.params, r.state);
    r.state.lastSeenMs = r.confirmed.lastSeenMs = nowMs_;
    if (firstStatus) HD_LOG("DEVICE", "%s state received (%s, %u.%u W)", r.cfg.name, st.output ? "on" : "off",
                            unsigned(st.powerDw / 10), unsigned(st.powerDw % 10));
    if (changed || firstStatus) emitState(uint8_t(i));
}

void DeviceManager::onShellyDone(shelly::ShellySession& s, uint32_t token, bool ok, uint32_t rttMs) {
    (void)s;
    if (!token) return;
    const int d = takeToken(token);
    if (d < 0 || size_t(d) >= count_) return;
    commandDone(uint8_t(d), token, ok, ok ? "" : (devices_[d]->shelly.lastError()[0] ? devices_[d]->shelly.lastError() : "Device did not respond"), rttMs);
}

void DeviceManager::onShellyLink(shelly::ShellySession& s) {
    const int i = s.userData();
    if (i < 0 || size_t(i) >= count_) return;
    const ConnectionState before = devices_[i]->state.connection;
    recomputeConnection(uint8_t(i));
    if (devices_[i]->state.connection != before) {
        HD_LOG("DEVICE", "%s is %s", devices_[i]->cfg.name, toString(devices_[i]->state.connection));
        emitState(uint8_t(i));
    }
}

void DeviceManager::printDiagnostics() const {
    for (size_t i = 0; i < count_; ++i) {
        const Runtime& r = *devices_[i];
        printf("[DEVICE] %-16s %-22s %-11s host=%s %s%s session=%s latency=%ums seen=%lus ago err='%s'\n", r.cfg.name,
               r.cfg.id, toString(r.state.connection), r.cfg.host, r.isShelly ? "shelly-gen" : "v", r.cfg.protocolVersion,
               r.isIr ? "ir" : r.isShelly ? (r.shelly.online() ? "online" : "polling") : tuya::toString(r.session.state()), r.state.latencyMs,
               r.state.lastSeenMs ? (unsigned long)((nowMs_ - r.state.lastSeenMs) / 1000) : 0ul, r.state.lastError);
    }
}

}  // namespace hd
