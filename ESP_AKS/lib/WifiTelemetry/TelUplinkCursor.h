#pragma once

#include <cstddef>
#include <cstdint>

// TelUplinkCursor — Wi-Fi TEST telemetri yolu: buluta (MQTT) en son verilen
// satırın seq'ini izler. SAF: donanım/FreeRTOS bağımlılığı YOK, thread-safe
// DEĞİL — çağıran (src/wifi_telemetry.cpp) ring mutex'iyle birlikte korur.
// Native test: test/test_native_wifi_resend.
//
// Neden: E22 köprüsünde AKS, heartbeat kesildikten sonra ~9 sn (LINK_TIMEOUT)
// daha satır gönderir. O sırada S3'ün interneti yoktur; satırlar yalnız
// TelLineRing'e girer. Eskiden MQTT dönünce bunlar geri gönderilmiyordu →
// her kesintide ~9 satır bulutta eksik kalıyordu. Artık MQTT bağlıyken her
// çağrıda ring'de olup henüz verilmemiş satırlar sırayla verilir.
//
// Sınır: MQTT bağlı SANILIRKEN (kopuşun fark edilmesinden önce) QoS 0 ile
// verilen satırlar "gönderildi" sayılır; o arada TCP'de kaybolanlar geri
// gelmez.
class TelUplinkCursor {
   public:
    void markSent(uint32_t seq) {
        has_ = true;
        last_ = seq;
    }
    // Ring temizlendiğinde (AKS yeniden başladı, seq 0'a döndü) çağrılır.
    void reset() {
        has_ = false;
        last_ = 0;
    }
    bool hasSent() const { return has_; }
    uint32_t lastSent() const { return last_; }

    // Ring'de henüz verilmemiş EN ESKİ satırı döndürür (işaretlemez —
    // gönderim başarılıysa çağıran markSent(seq) der). Verilmeden ring'den
    // düşmüş satır sayısı `*lost`a EKLENİR (nullptr olabilir; her boşluk bir
    // kez sayılır). `*text` ring'in içini gösterir: yalnız ring'in mutex'i
    // tutulurken geçerli — çağıran kopyalamalı.
    template <class Ring>
    bool nextUnsent(const Ring& ring, uint32_t* seq, const char** text,
                    size_t* len, uint32_t* lost) {
        if (ring.empty()) return false;
        if (has_ && ring.oldestSeq() > last_ + 1u) {
            if (lost != nullptr) *lost += ring.oldestSeq() - last_ - 1u;
            last_ = ring.oldestSeq() - 1u;  // aynı boşluk tekrar sayılmasın
        }
        const size_t i = has_ ? ring.indexAfter(last_) : 0;
        return ring.lineAt(i, seq, text, len);
    }

    // Kolaylık (tek iş parçacığı / testler): verilmemiş satırları sırayla
    // `send(seq, text, len)` ile verir; `send` false dönerse (ör. MQTT outbox
    // dolu) durur, kalanlar sonraki çağrıda denenir. Döner: verilen satır sayısı.
    template <class Ring, class SendFn>
    size_t flush(const Ring& ring, SendFn send, uint32_t* lost) {
        size_t sent = 0;
        uint32_t seq = 0;
        const char* text = nullptr;
        size_t len = 0;
        while (nextUnsent(ring, &seq, &text, &len, lost)) {
            if (!send(seq, text, len)) break;
            markSent(seq);
            ++sent;
        }
        return sent;
    }

   private:
    bool has_ = false;
    uint32_t last_ = 0;
};
