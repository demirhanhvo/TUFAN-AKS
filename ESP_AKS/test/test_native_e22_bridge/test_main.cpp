// E22 köprüsü ([env:esp32s3_e22bridge]) — saf parçaların testleri.
//
// Köprü modunda ESP32-S3, AKS anakartındaki E22 LoRa modülünün YERİNE takılır:
// AKS firmware'i hiç değişmeden E22'ye yazdığı baytları S3 okur, TEL
// satırlarını Wi-Fi'den yayınlar ve AKS'e 0xB0 heartbeat'i verir.
//   * TelLineAssembler: UART bayt akışından tam TEL satırları (E22 ayar
//     komutlarının ikili çöpü arada olsa bile)
//   * E22BridgeHeartbeat: heartbeat yalnız yukarı yol hazırken
// En önemli test: AKS'in GERÇEK Telemetry::sendStatus çıktısı (fake UART'a
// yazılan baytlar) toplayıcıdan bayt bayt aynı satır olarak çıkmalı.
#include <unity.h>

#include <cstring>
#include <string>
#include <vector>

#include "E22BridgeHeartbeat.h"
#include "SystemConfig.h"
#include "TelLineAssembler.h"
#include "Telemetry.h"

extern std::string g_e22_wire;

using Asm = TelLineAssembler<LORA_TEL_FRAME_MAX_BYTES>;

void setUp() { g_e22_wire.clear(); }
void tearDown() {}

static std::vector<Asm::Line> feedAll(Asm& a, const std::string& bytes, int* bad = nullptr) {
    std::vector<Asm::Line> out;
    Asm::Line l{};
    for (unsigned char c : bytes) {
        const Asm::Result r = a.feed(c, &l);
        if (r == Asm::Result::LINE) out.push_back(l);
        if (r == Asm::Result::BAD && bad != nullptr) ++*bad;
    }
    return out;
}

static TelemetryData sample(uint32_t ts) {
    TelemetryData d = {};
    d.TEL_motorRpm = 398;
    d.TEL_motorVoltageDeciV = 793;
    d.TEL_motorDataValid = true;
    d.TEL_bmsCellVoltageMaxDeciMv = 33291;
    d.TEL_bmsCellVoltageMinDeciMv = 33152;
    d.TEL_bmsTempHighestC = 33;
    d.TEL_bmsTempLowestC = 30;
    d.TEL_bmsSystemState = 1;
    d.TEL_bmsPackVoltageDeciV = 797;
    d.TEL_bmsCurrentCentiA = -1235;
    d.TEL_bmsSocHundredths = 8874;
    d.TEL_bmsDataValid = true;
    d.TEL_timestampMs = ts;
    d.TEL_speedKmhX10 = 420;
    return d;
}

static void test_real_aks_output_roundtrips_byte_exact() {
    Telemetry t;
    t.begin();
    t.sendStatus(sample(1000));
    t.sendStatus(sample(2000));
    t.sendStatus(sample(3000));
    TEST_ASSERT_TRUE(g_e22_wire.size() > 0);

    Asm a;
    const auto lines = feedAll(a, g_e22_wire);
    TEST_ASSERT_EQUAL(3, (int)lines.size());
    std::string joined;
    for (size_t i = 0; i < lines.size(); ++i) {
        TEST_ASSERT_EQUAL_UINT32(i, lines[i].seq);
        joined.append(lines[i].text, lines[i].len);
    }
    TEST_ASSERT_EQUAL_STRING(g_e22_wire.c_str(), joined.c_str());
}

static void test_binary_config_garbage_before_line_is_dropped() {
    // LoraLink::configureE22: C1 00 09 (oku), C0 ... (yaz) — '\n' içermeyen
    // ikili baytlar, ardından normal TEL satırı.
    const std::string garbage("\xC1\x00\x09\xC0\x00\x09\x12\x34\x61", 9);
    const std::string tel = "TEL,2,7,398,793,0,1,0,33291,33152,33,30,1,797,-1235,8874,1,1000,420\r\n";
    Asm a;
    int bad = 0;
    const auto lines = feedAll(a, garbage + tel, &bad);
    TEST_ASSERT_EQUAL(1, (int)lines.size());
    TEST_ASSERT_EQUAL_STRING(tel.c_str(), lines[0].text);
    TEST_ASSERT_EQUAL_UINT32(7, lines[0].seq);
    TEST_ASSERT_EQUAL(0, bad);
}

static void test_garbage_containing_newline_counts_bad_then_recovers() {
    // Ayar baytlarından biri 0x0A olabilir (ör. kanal/adres) → yarım "satır".
    const std::string tel = "TEL,2,8,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n";
    Asm a;
    int bad = 0;
    const auto lines = feedAll(a, std::string("\xC0\x00\x0A\x05", 4) + tel, &bad);
    TEST_ASSERT_EQUAL(1, (int)lines.size());
    TEST_ASSERT_EQUAL(1, bad);
    TEST_ASSERT_EQUAL_UINT32(8, lines[0].seq);
}

static void test_rejects_malformed_lines() {
    const char* badLines[] = {
        "TEL,2,1,2,3\r\n",                                                   // eksik alan
        "TEL,2,1,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0,9\r\n",                // fazla alan
        "TEL,2,x,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n",                  // sayı değil
        "TEL,2,,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n",                   // boş alan
        "TEL,2,-1,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n",                 // negatif seq
        "TEL,2,99999999999,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n",        // taşma
        "HELLO\r\n",
    };
    for (const char* s : badLines) {
        Asm a;
        int bad = 0;
        TEST_ASSERT_EQUAL_MESSAGE(0, (int)feedAll(a, s, &bad).size(), s);
        TEST_ASSERT_EQUAL_MESSAGE(1, bad, s);
    }
}

static void test_negative_current_and_temps_accepted() {
    Asm a;
    const auto l = feedAll(a, "TEL,2,3,0,0,0,1,0,1,1,-5,-12,1,700,-55000,5000,1,5,0\n");
    TEST_ASSERT_EQUAL(1, (int)l.size());
    // LF-only giriş de CRLF'e normalize edilir (logger/monitor aynı satırı görür).
    TEST_ASSERT_EQUAL_STRING("TEL,2,3,0,0,0,1,0,1,1,-5,-12,1,700,-55000,5000,1,5,0\r\n", l[0].text);
}

static void test_overlong_line_dropped_and_next_line_ok() {
    Asm a;
    int bad = 0;
    std::string junk(400, 'A');
    const std::string tel = "TEL,2,9,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n";
    const auto lines = feedAll(a, junk + "\r\n" + tel, &bad);
    TEST_ASSERT_EQUAL(1, bad);
    TEST_ASSERT_EQUAL(1, (int)lines.size());
    TEST_ASSERT_EQUAL_UINT32(9, lines[0].seq);
}

static void test_byte_by_byte_split_across_reads() {
    // UART okumaları satırı keyfi yerden böler — sonuç değişmemeli.
    const std::string tel = "TEL,2,11,0,0,0,1,0,1,1,0,0,2,700,0,5000,1,5,0\r\n";
    Asm a;
    std::vector<Asm::Line> all;
    for (size_t cut = 0; cut < tel.size(); cut += 7) {
        auto part = feedAll(a, tel.substr(cut, 7));
        all.insert(all.end(), part.begin(), part.end());
    }
    TEST_ASSERT_EQUAL(1, (int)all.size());
    TEST_ASSERT_EQUAL_UINT32(11, all[0].seq);
}

static void test_heartbeat_only_while_uplink_ready() {
    E22BridgeHeartbeat hb(1000);
    TEST_ASSERT_FALSE(hb.tick(0, false));
    TEST_ASSERT_FALSE(hb.tick(5000, false));
    TEST_ASSERT_TRUE(hb.tick(5001, true));    // hazır olur olmaz hemen
    TEST_ASSERT_FALSE(hb.tick(5500, true));
    TEST_ASSERT_TRUE(hb.tick(6001, true));    // periyot
    TEST_ASSERT_FALSE(hb.tick(6500, false));  // Wi-Fi koptu → sus
    TEST_ASSERT_FALSE(hb.tick(9000, false));
    TEST_ASSERT_TRUE(hb.tick(9100, true));    // geri geldi → hemen
    TEST_ASSERT_EQUAL_UINT32(3, hb.sentCount());
}

static void test_heartbeat_period_beats_aks_link_timeout() {
    // AKS LINK_TIMEOUT_MS içinde en az birkaç heartbeat düşmeli.
    TEST_ASSERT_TRUE(E22BR_HB_PERIOD_MS * 3U <= LINK_TIMEOUT_MS);
    TEST_ASSERT_EQUAL_HEX8(0xB0, UKS_HEARTBEAT_BYTE);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_real_aks_output_roundtrips_byte_exact);
    RUN_TEST(test_binary_config_garbage_before_line_is_dropped);
    RUN_TEST(test_garbage_containing_newline_counts_bad_then_recovers);
    RUN_TEST(test_rejects_malformed_lines);
    RUN_TEST(test_negative_current_and_temps_accepted);
    RUN_TEST(test_overlong_line_dropped_and_next_line_ok);
    RUN_TEST(test_byte_by_byte_split_across_reads);
    RUN_TEST(test_heartbeat_only_while_uplink_ready);
    RUN_TEST(test_heartbeat_period_beats_aks_link_timeout);
    return UNITY_END();
}
