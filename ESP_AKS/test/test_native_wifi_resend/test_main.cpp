// Wi-Fi TEST telemetri yolu — TelUplinkCursor: MQTT dönünce ring'de olup
// buluta verilmemiş satırların sırayla (yeniden) verilmesi.
#include <unity.h>

#include <cstdio>
#include <string>
#include <vector>

#include "TelLineRing.h"
#include "TelUplinkCursor.h"

using Ring = TelLineRing<8, 32>;

static void pushSeq(Ring& r, uint32_t seq) {
    char line[32];
    const int n = snprintf(line, sizeof(line), "TEL,2,%lu\r\n", (unsigned long)seq);
    TEST_ASSERT_TRUE(r.push(seq, line, (size_t)n));
}

struct Sink {
    std::vector<uint32_t> seqs;
    std::vector<std::string> lines;
    size_t acceptLimit = 1000;  // bu kadar kabul edip sonra false döner (outbox dolu)
    bool operator()(uint32_t seq, const char* text, size_t len) {
        if (seqs.size() >= acceptLimit) return false;
        seqs.push_back(seq);
        lines.emplace_back(text, len);
        return true;
    }
};

// flush'a Sink'i referansla geçir (kopya değil).
static size_t flush(TelUplinkCursor& c, const Ring& r, Sink& s, uint32_t* lost) {
    return c.flush(r, [&s](uint32_t q, const char* t, size_t l) { return s(q, t, l); }, lost);
}

void setUp(void) {}
void tearDown(void) {}

void test_nothing_sent_yet_flushes_whole_ring_in_order(void) {
    Ring r;
    TelUplinkCursor c;
    for (uint32_t s = 0; s < 3; ++s) pushSeq(r, s);
    Sink sink;
    TEST_ASSERT_EQUAL(3, flush(c, r, sink, nullptr));
    TEST_ASSERT_EQUAL(3, sink.seqs.size());
    TEST_ASSERT_EQUAL_UINT32(0, sink.seqs[0]);
    TEST_ASSERT_EQUAL_UINT32(2, sink.seqs[2]);
    TEST_ASSERT_EQUAL_STRING("TEL,2,1\r\n", sink.lines[1].c_str());
    TEST_ASSERT_TRUE(c.hasSent());
    TEST_ASSERT_EQUAL_UINT32(2, c.lastSent());
}

void test_second_flush_sends_only_new_lines(void) {
    Ring r;
    TelUplinkCursor c;
    Sink sink;
    pushSeq(r, 0);
    pushSeq(r, 1);
    flush(c, r, sink, nullptr);
    TEST_ASSERT_EQUAL(0, flush(c, r, sink, nullptr));  // yeni satır yok
    pushSeq(r, 2);
    TEST_ASSERT_EQUAL(1, flush(c, r, sink, nullptr));
    TEST_ASSERT_EQUAL(3, sink.seqs.size());
    TEST_ASSERT_EQUAL_UINT32(2, sink.seqs[2]);
}

// Asıl senaryo: link-timeout penceresinde gelen satırlar MQTT yokken ring'e
// girer; bağlantı dönünce tek flush hepsini sırayla verir.
void test_lines_buffered_while_offline_are_sent_after_reconnect(void) {
    Ring r;
    TelUplinkCursor c;
    Sink sink;
    for (uint32_t s = 0; s <= 4; ++s) pushSeq(r, s);
    flush(c, r, sink, nullptr);                         // 0..4 çevrimiçi verildi
    for (uint32_t s = 5; s <= 9; ++s) pushSeq(r, s);    // çevrimdışı (flush yok)
    uint32_t lost = 0;
    TEST_ASSERT_EQUAL(5, flush(c, r, sink, &lost));     // bağlantı döndü
    TEST_ASSERT_EQUAL_UINT32(0, lost);
    TEST_ASSERT_EQUAL(10, sink.seqs.size());
    for (uint32_t s = 0; s <= 9; ++s) TEST_ASSERT_EQUAL_UINT32(s, sink.seqs[s]);
}

void test_send_failure_stops_and_retries_later(void) {
    Ring r;
    TelUplinkCursor c;
    Sink sink;
    for (uint32_t s = 0; s < 5; ++s) pushSeq(r, s);
    sink.acceptLimit = 2;  // outbox dolu
    TEST_ASSERT_EQUAL(2, flush(c, r, sink, nullptr));
    TEST_ASSERT_EQUAL_UINT32(1, c.lastSent());
    sink.acceptLimit = 1000;
    TEST_ASSERT_EQUAL(3, flush(c, r, sink, nullptr));
    TEST_ASSERT_EQUAL(5, sink.seqs.size());
    for (uint32_t s = 0; s < 5; ++s) TEST_ASSERT_EQUAL_UINT32(s, sink.seqs[s]);  // tekrar yok
}

void test_lines_overwritten_before_sending_are_counted_once(void) {
    Ring r;  // 8 satır
    TelUplinkCursor c;
    Sink sink;
    pushSeq(r, 0);
    flush(c, r, sink, nullptr);                          // 0 verildi
    for (uint32_t s = 1; s <= 12; ++s) pushSeq(r, s);    // ring'de 5..12 kalır
    uint32_t lost = 0;
    TEST_ASSERT_EQUAL(8, flush(c, r, sink, &lost));
    TEST_ASSERT_EQUAL_UINT32(4, lost);                   // 1..4 kayıp
    TEST_ASSERT_EQUAL_UINT32(5, sink.seqs[1]);
    TEST_ASSERT_EQUAL(0, flush(c, r, sink, &lost));
    TEST_ASSERT_EQUAL_UINT32(4, lost);                   // ikinci kez sayılmaz
}

// AKS yeniden başladı: ring temizlenir, imleç sıfırlanır; yeni (küçük) seq'ler
// eski yüksek imleç yüzünden takılıp kalmamalı.
void test_reset_after_source_restart_sends_new_low_seqs(void) {
    Ring r;
    TelUplinkCursor c;
    Sink sink;
    for (uint32_t s = 100; s < 103; ++s) pushSeq(r, s);
    flush(c, r, sink, nullptr);
    r.clear();
    c.reset();
    pushSeq(r, 0);
    pushSeq(r, 1);
    uint32_t lost = 0;
    TEST_ASSERT_EQUAL(2, flush(c, r, sink, &lost));
    TEST_ASSERT_EQUAL_UINT32(0, lost);
    TEST_ASSERT_EQUAL_UINT32(0, sink.seqs[3]);
    TEST_ASSERT_EQUAL_UINT32(1, sink.seqs[4]);
}

void test_empty_ring_does_nothing(void) {
    Ring r;
    TelUplinkCursor c;
    Sink sink;
    uint32_t lost = 0;
    TEST_ASSERT_EQUAL(0, flush(c, r, sink, &lost));
    TEST_ASSERT_FALSE(c.hasSent());
    TEST_ASSERT_EQUAL_UINT32(0, lost);
}

void test_line_at_bounds(void) {
    Ring r;
    pushSeq(r, 7);
    uint32_t seq = 0;
    const char* text = nullptr;
    size_t len = 0;
    TEST_ASSERT_TRUE(r.lineAt(0, &seq, &text, &len));
    TEST_ASSERT_EQUAL_UINT32(7, seq);
    TEST_ASSERT_EQUAL(9, len);
    TEST_ASSERT_FALSE(r.lineAt(1, &seq, &text, &len));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_nothing_sent_yet_flushes_whole_ring_in_order);
    RUN_TEST(test_second_flush_sends_only_new_lines);
    RUN_TEST(test_lines_buffered_while_offline_are_sent_after_reconnect);
    RUN_TEST(test_send_failure_stops_and_retries_later);
    RUN_TEST(test_lines_overwritten_before_sending_are_counted_once);
    RUN_TEST(test_reset_after_source_restart_sends_new_low_seqs);
    RUN_TEST(test_empty_ring_does_nothing);
    RUN_TEST(test_line_at_bounds);
    return UNITY_END();
}
