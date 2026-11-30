// Shelly local API: response parsing (bodies recorded from a Shelly Plus Plug US,
// firmware 1.1.0, with the device ID/MAC replaced), paths, and the plug profile.
#include <unity.h>

#include <cstring>
#include <string>

#include "drivers/shelly/ShellyApi.h"
#include "profiles/Profile.h"
#include "storage/ConfigCodec.h"

using namespace hd;
using namespace hd::shelly;

void setUp() {}
void tearDown() {}

static const char* kInfoGen2 =
    R"({"name":"Freezer 2","id":"shellyplugus-000000000001","mac":"000000000001","slot":1,"model":"SNPL-00116US",)"
    R"("gen":2,"fw_id":"20231219-133953/1.1.0-g34b5d4f","ver":"1.1.0","app":"PlugUS","auth_en":false,"auth_domain":null})";
static const char* kInfoUnnamed =
    R"({"name":null,"id":"shellyplugus-000000000002","mac":"000000000002","slot":1,"model":"SNPL-00116US",)"
    R"("gen":2,"fw_id":"20231219-133953/1.1.0-g34b5d4f","ver":"1.1.0","app":"PlugUS","auth_en":false,"auth_domain":null})";
static const char* kStatusGen2 =
    R"({"id":0, "source":"SHC", "output":false, "apower":0.0, "voltage":121.9, "current":0.000,)"
    R"( "aenergy":{"total":238646.957,"by_minute":[0.000,0.000,0.000],"minute_ts":1796033267},"temperature":{"tC":37.0, "tF":98.7}})";
static const char* kStatusGen2On =
    R"({"id":0,"source":"HTTP","output":true,"apower":85.24,"voltage":120.4,"current":0.712,"aenergy":{"total":1532.4}})";
// Gen1 shapes from the Shelly Gen1 API documentation.
static const char* kInfoGen1 = R"({"type":"SHPLG-U1","mac":"000000000003","auth":false,"fw":"20230913-114008/v1.14.0","num_outputs":1,"num_meters":1})";
static const char* kStatusGen1 =
    R"({"wifi_sta":{"connected":true},"relays":[{"ison":true,"has_timer":false}],"meters":[{"power":12.5,"is_valid":true,"total":6000}]})";

void test_parse_info() {
    Info i;
    TEST_ASSERT_TRUE(parseInfo(kInfoGen2, strlen(kInfoGen2), i));
    TEST_ASSERT_EQUAL_UINT8(2, i.gen);
    TEST_ASSERT_EQUAL_STRING("shellyplugus-000000000001", i.id);
    TEST_ASSERT_EQUAL_STRING("Freezer 2", i.name);
    TEST_ASSERT_FALSE(i.authEnabled);
    TEST_ASSERT_EQUAL_STRING("Shelly Plug US", friendlyModel(i).c_str());
    TEST_ASSERT_EQUAL(int(DeviceType::Plug), int(deviceTypeFor(i)));

    TEST_ASSERT_TRUE(parseInfo(kInfoUnnamed, strlen(kInfoUnnamed), i));
    TEST_ASSERT_EQUAL_STRING("", i.name);  // JSON null -> no name

    TEST_ASSERT_TRUE(parseInfo(kInfoGen1, strlen(kInfoGen1), i));
    TEST_ASSERT_EQUAL_UINT8(1, i.gen);
    TEST_ASSERT_EQUAL_STRING("", i.id);  // Gen1 ID comes from mDNS
    TEST_ASSERT_EQUAL_STRING("Shelly Plug", friendlyModel(i).c_str());

    TEST_ASSERT_FALSE(parseInfo("{}", 2, i));
    TEST_ASSERT_FALSE(parseInfo("not json", 8, i));
}

void test_parse_status() {
    Status s;
    TEST_ASSERT_TRUE(parseStatus(kStatusGen2, strlen(kStatusGen2), 2, 0, s));
    TEST_ASSERT_FALSE(s.output);
    TEST_ASSERT_TRUE(s.hasMeter);
    TEST_ASSERT_EQUAL_UINT32(0, s.powerDw);
    TEST_ASSERT_EQUAL_UINT16(1219, s.voltageDv);
    TEST_ASSERT_EQUAL_UINT32(238647, s.energyWh);

    TEST_ASSERT_TRUE(parseStatus(kStatusGen2On, strlen(kStatusGen2On), 2, 0, s));
    TEST_ASSERT_TRUE(s.output);
    TEST_ASSERT_EQUAL_UINT32(852, s.powerDw);
    TEST_ASSERT_EQUAL_UINT16(712, s.currentMa);

    TEST_ASSERT_TRUE(parseStatus(kStatusGen1, strlen(kStatusGen1), 1, 0, s));
    TEST_ASSERT_TRUE(s.output);
    TEST_ASSERT_EQUAL_UINT32(125, s.powerDw);
    TEST_ASSERT_EQUAL_UINT32(100, s.energyWh);  // 6000 watt-minutes

    TEST_ASSERT_FALSE(parseStatus(R"({"id":0})", 8, 2, 0, s));
}

void test_http_and_paths() {
    const std::string raw = std::string("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n") + kStatusGen2On;
    HttpResponse r;
    TEST_ASSERT_TRUE(parseHttpResponse(raw.data(), raw.size(), r));
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_UINT32(strlen(kStatusGen2On), r.bodyLen);
    const char* unauth = "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Digest\r\n\r\n";
    TEST_ASSERT_TRUE(parseHttpResponse(unauth, strlen(unauth), r));
    TEST_ASSERT_EQUAL_INT(401, r.status);
    TEST_ASSERT_FALSE(parseHttpResponse("garbage", 7, r));

    TEST_ASSERT_EQUAL_STRING("/rpc/Switch.Set?id=0&on=true", setPath(2, 0, true).c_str());
    TEST_ASSERT_EQUAL_STRING("/relay/0?turn=off", setPath(1, 0, false).c_str());
    TEST_ASSERT_EQUAL_STRING("/rpc/Switch.GetStatus?id=0", statusPath(3, 0).c_str());
    TEST_ASSERT_TRUE(parseSetReply(R"({"was_on":false})", 16, 2));
    TEST_ASSERT_FALSE(parseSetReply(R"({"code":-103,"message":"x"})", 27, 2));
    TEST_ASSERT_EQUAL_STRING("GET /shelly HTTP/1.0\r\nHost: 192.0.2.5\r\nConnection: close\r\n\r\n",
                             buildGet("192.0.2.5", "/shelly").c_str());
}

void test_profile_roundtrip() {
    const profiles::IProfile* p = profiles::findProfile("shelly-switch");
    TEST_ASSERT_NOT_NULL(p);
    ProfileParams params;
    TEST_ASSERT_TRUE(p->capabilities(params) & cap::PowerMeter);
    Status s;
    TEST_ASSERT_TRUE(parseStatus(kStatusGen2On, strlen(kStatusGen2On), 2, 0, s));
    tuya::Dps d;
    toDps(s, d);
    DeviceState st;
    TEST_ASSERT_TRUE(p->applyDps(d, params, st));
    TEST_ASSERT_TRUE(st.known);
    TEST_ASSERT_TRUE(st.power);
    TEST_ASSERT_TRUE(st.hasMeter);
    TEST_ASSERT_EQUAL_UINT32(852, st.powerDw);
    TEST_ASSERT_EQUAL_UINT16(1204, st.voltageDv);
    TEST_ASSERT_FALSE(p->applyDps(d, params, st));  // no change the second time

    DeviceCommand c;
    c.type = CommandType::SetPower;
    c.value = 0;
    tuya::Dps out;
    TEST_ASSERT_TRUE(p->buildDps(c, params, st, out));
    TEST_ASSERT_EQUAL_UINT32(1, out.size());
    TEST_ASSERT_FALSE(out.get(kDpOutput)->b);
}

void test_config_roundtrip() {
    const char* json = R"({"schemaVersion":1,"devices":[{"id":"shellyplugus-000000000001","name":"Freezer 2",)"
                       R"("type":"plug","driver":"shelly","generation":"2","lastKnownIp":"192.0.2.42"}]})";
    AppConfig* cfg = new AppConfig();
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Ok), int(configFromJson(json, *cfg)));
    TEST_ASSERT_EQUAL_UINT8(1, cfg->deviceCount);
    const DeviceConfig& d = cfg->devices[0];
    TEST_ASSERT_EQUAL(int(DriverType::Shelly), int(d.driver));
    TEST_ASSERT_EQUAL_STRING("2", d.protocolVersion);
    TEST_ASSERT_EQUAL_STRING("shelly-switch", d.profile);
    TEST_ASSERT_EQUAL_UINT16(80, d.port);
    TEST_ASSERT_EQUAL_STRING("", d.credentialRef);
    const std::string out = configToJson(*cfg);
    TEST_ASSERT_NOT_NULL(strstr(out.c_str(), "\"driver\":\"shelly\""));
    TEST_ASSERT_NULL(strstr(out.c_str(), "credentialRef"));
    AppConfig* again = new AppConfig();
    TEST_ASSERT_EQUAL(int(ConfigLoadResult::Ok), int(configFromJson(out, *again)));
    TEST_ASSERT_EQUAL_STRING("192.0.2.42", again->devices[0].host);
    delete cfg;
    delete again;
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_parse_info);
    RUN_TEST(test_parse_status);
    RUN_TEST(test_http_and_paths);
    RUN_TEST(test_profile_roundtrip);
    RUN_TEST(test_config_roundtrip);
    return UNITY_END();
}
