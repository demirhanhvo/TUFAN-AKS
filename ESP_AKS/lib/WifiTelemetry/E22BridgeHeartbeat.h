#pragma once

#include <cstdint>

// E22BridgeHeartbeat — E22 köprüsü ([env:esp32s3_e22bridge]) heartbeat
// zamanlayıcısı. SAF (native test: test/test_native_e22_bridge).
//
// AKS firmware'i (UplinkScheduler) yalnızca karşı taraftan UKS_HEARTBEAT_BYTE
// (0xB0) aldığı sürece "link UP" sayar ve TEL gönderir; LINK_TIMEOUT_MS
// (9 sn) boyunca heartbeat gelmezse "link DOWN" → satırları OfflineBuffer'a
// yazar, heartbeat geri gelince REPLAY eder. Köprü bu sözleşmeyi Wi-Fi'nin
// durumuna bağlar:
//   * yukarı yol (uplink) hazır → her `periodMs`'de bir heartbeat
//     (hazır olduğu ilk anda hemen bir tane: link beklemeden UP olsun);
//   * hazır değil → heartbeat YOK → AKS ~9 sn sonra tamponlamaya başlar,
//     Wi-Fi dönünce biriken satırları kendisi yeniden yollar (veri kaybı yok).
// "Hazır"ın tanımı (Wi-Fi IP'si var mı, MQTT de bağlı olmalı mı) çağıranın
// kararıdır — bkz. SystemConfig.h E22BR_HB_REQUIRE_MQTT.
class E22BridgeHeartbeat {
   public:
    explicit E22BridgeHeartbeat(uint32_t periodMs) : periodMs_(periodMs) {}

    // Her döngüde çağrılır; true → şimdi bir heartbeat baytı gönder.
    bool tick(uint64_t nowMs, bool uplinkReady) {
        if (!uplinkReady) {
            wasReady_ = false;
            return false;
        }
        if (!wasReady_ || (nowMs - lastSentMs_) >= periodMs_) {
            wasReady_ = true;
            lastSentMs_ = nowMs;
            ++sent_;
            return true;
        }
        return false;
    }

    uint32_t sentCount() const { return sent_; }

   private:
    uint32_t periodMs_;
    uint64_t lastSentMs_ = 0;
    bool wasReady_ = false;
    uint32_t sent_ = 0;
};
