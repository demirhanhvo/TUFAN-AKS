// ESP32-S3 E22 KÖPRÜSÜ firmware'i — yalnız [env:esp32s3_e22bridge].
//
// LoRa'nın çalışmadığı durum için YEDEK yol: S3, AKS anakartındaki E22 LoRa
// modülünün yuvasına onun YERİNE bağlanır. AKS firmware'i hiç değişmez.
//
//   AKS ESP32 ──UART2 9600 (IO16)──> S3 GPIO5 ── TelLineAssembler ──┐
//   (Telemetry::sendStatus, E22'ye                                  │
//    yazdığının aynısı, 1 Hz + replay)                              ▼
//                                                   WifiTelemetry_pushLine
//                                                   (ring/HTTP + MQTT — S3
//                                                    Wi-Fi testindeki kod)
//   AKS ESP32 <──UART2 (IO17)── S3 GPIO6 ── 0xB0 heartbeat (Wi-Fi hazırken)
//   AKS IO35 (AUX) <── S3 GPIO7 = 1 ("modül hazır")
//
// AKS tarafındaki davranış (kod değişmeden, LoRa'daki gibi):
//   * heartbeat geliyor → link UP → TEL satırlarını yollar;
//   * Wi-Fi koptu → köprü heartbeat'i keser → AKS ~9 sn sonra link DOWN der,
//     satırları OfflineBuffer'a yazar; Wi-Fi dönünce heartbeat başlar ve AKS
//     biriken satırları REPLAY eder (yeni seq, eski ts) → veri kaybolmaz.
//   * Boot'ta ve uzun DOWN'da LoraLink E22'ye ikili ayar komutları yollar;
//     köprü cevap vermez (AKS logunda E22 ayar hatası görünür, zararsızdır),
//     komut baytları TelLineAssembler'da çöp olarak atılır.
//
// Bu firmware'de SAHTE veri YOK: yayınlanan her satır AKS'ten gelir.

#include "SystemConfig.h"

#if AKS_S3_E22BRIDGE

#include <atomic>
#include <cstdio>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "E22BridgeHeartbeat.h"
#include "TelLineAssembler.h"
#include "wifi_telemetry.h"

#ifndef FW_VERSION
#define FW_VERSION "dev"
#endif

static constexpr const char* TAG = "E22_BRIDGE";

namespace {

using Assembler = TelLineAssembler<LORA_TEL_FRAME_MAX_BYTES>;

std::atomic<uint32_t> s_lines{0};      // AKS'ten alınan geçerli TEL satırı
std::atomic<uint32_t> s_bad{0};        // TEL olmayan / bozuk satır
std::atomic<uint32_t> s_hb{0};         // AKS'e gönderilen heartbeat
std::atomic<uint32_t> s_rxBytes{0};    // UART'tan okunan toplam bayt
std::atomic<int64_t> s_lastLineUs{0};  // son geçerli satırın zamanı
std::atomic<bool> s_hbOn{false};       // heartbeat şu an veriliyor mu

uint64_t nowMs() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }

bool uplinkReady() {
    if (!WifiTelemetry_isWifiUp()) return false;
    return E22BR_HB_REQUIRE_MQTT ? WifiTelemetry_isMqttUp() : true;
}

int statusExtra(char* out, size_t len) {
    const int64_t last = s_lastLineUs.load();
    const long ageMs = last == 0 ? -1 : static_cast<long>((esp_timer_get_time() - last) / 1000);
    return snprintf(out, len,
                    ",\"aksLines\":%lu,\"aksBad\":%lu,\"aksLastMsAgo\":%ld,"
                    "\"hbSent\":%lu,\"hbOn\":%s,\"uartBytes\":%lu",
                    (unsigned long)s_lines.load(), (unsigned long)s_bad.load(), ageMs,
                    (unsigned long)s_hb.load(), s_hbOn.load() ? "true" : "false",
                    (unsigned long)s_rxBytes.load());
}

bool initUart() {
    uart_config_t cfg = {};
    cfg.baud_rate = E22BR_UART_BAUD;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;
    esp_err_t err = uart_driver_install(E22BR_UART_NUM, 2048, 0, 0, nullptr, 0);
    if (err == ESP_OK) err = uart_param_config(E22BR_UART_NUM, &cfg);
    if (err == ESP_OK) {
        err = uart_set_pin(E22BR_UART_NUM, E22BR_TX_GPIO, E22BR_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART kurulamadi: %s", esp_err_to_name(err));
        return false;
    }
    // AKS kopukken RX hattı boşta kalmasın (gürültüden sahte bayt gelmesin).
    gpio_set_pull_mode(static_cast<gpio_num_t>(E22BR_RX_GPIO), GPIO_PULLUP_ONLY);
    return true;
}

void initAux() {
    // E22 AUX: 1 = modül boşta/hazır. AKS (LoRa_txSend, LoraLink) göndermeden
    // önce buna bakar; köprü hiç meşgul olmadığı için sürekli 1.
    const gpio_num_t aux = static_cast<gpio_num_t>(E22BR_AUX_GPIO);
    gpio_reset_pin(aux);
    gpio_set_direction(aux, GPIO_MODE_OUTPUT);
    gpio_set_level(aux, 1);
}

void vTask_Bridge(void*) {
    esp_task_wdt_add(nullptr);
    if (!initUart()) {
        // Aracı/S3'ü yeniden başlatmaz; Wi-Fi durumu yine /status'ta görünür.
        while (true) { esp_task_wdt_reset(); vTaskDelay(pdMS_TO_TICKS(1000)); }
    }

    Assembler assembler;
    Assembler::Line line{};
    E22BridgeHeartbeat hb(E22BR_HB_PERIOD_MS);
    uint8_t buf[128];
    uint64_t lastLog = nowMs();
    bool lastHbOn = false;

    while (true) {
        esp_task_wdt_reset();

        const int n = uart_read_bytes(E22BR_UART_NUM, buf, sizeof(buf), pdMS_TO_TICKS(20));
        if (n > 0) s_rxBytes.fetch_add(static_cast<uint32_t>(n));
        for (int i = 0; i < n; ++i) {
            const Assembler::Result r = assembler.feed(buf[i], &line);
            if (r == Assembler::Result::LINE) {
                s_lines.fetch_add(1);
                s_lastLineUs.store(esp_timer_get_time());
                WifiTelemetry_pushLine(line.text, line.len, line.seq);
            } else if (r == Assembler::Result::BAD) {
                s_bad.fetch_add(1);
            }
        }

        const bool ready = uplinkReady();
        if (hb.tick(nowMs(), ready)) {
            const uint8_t b = UKS_HEARTBEAT_BYTE;
            uart_write_bytes(E22BR_UART_NUM, &b, 1);
            s_hb.fetch_add(1);
        }
        s_hbOn.store(ready);
        if (ready != lastHbOn) {
            lastHbOn = ready;
            if (ready) {
                ESP_LOGI(TAG, "Yukari yol hazir -> AKS'e heartbeat basladi (link UP olacak)");
            } else {
                ESP_LOGW(TAG, "Yukari yol yok -> heartbeat kesildi (AKS ~%u sn sonra "
                              "tamponlar, sonra replay eder)",
                         (unsigned)(LINK_TIMEOUT_MS / 1000U));
            }
        }

        if (nowMs() - lastLog >= 10000U) {
            lastLog = nowMs();
            const int64_t last = s_lastLineUs.load();
            ESP_LOGI(TAG, "AKS satir=%lu bozuk=%lu uart_bayt=%lu hb=%lu son_satir=%s",
                     (unsigned long)s_lines.load(), (unsigned long)s_bad.load(),
                     (unsigned long)s_rxBytes.load(), (unsigned long)s_hb.load(),
                     last == 0 ? "HIC YOK (kablo/GND/baud?)" : "var");
        }
    }
}

}  // namespace

extern "C" void app_main() {
    ESP_LOGW(TAG, "==================================================");
    ESP_LOGW(TAG, " ESP32-S3 E22 KOPRUSU (%s) - LoRa yerine Wi-Fi", FW_VERSION);
    ESP_LOGW(TAG, " AKS UART: RX=GPIO%d TX=GPIO%d AUX=GPIO%d @%d baud",
             E22BR_RX_GPIO, E22BR_TX_GPIO, E22BR_AUX_GPIO, E22BR_UART_BAUD);
    ESP_LOGW(TAG, " Heartbeat: %s", E22BR_HB_REQUIRE_MQTT ? "Wi-Fi + MQTT bagliyken" : "Wi-Fi bagliyken");
    ESP_LOGW(TAG, "==================================================");
    ESP_LOGI(TAG, "RESET SEBEBI: %d", static_cast<int>(esp_reset_reason()));

    initAux();  // AKS'in ilk AUX kontrolünden önce
    WifiTelemetry_setStatusExtra(statusExtra);
    WifiTelemetry_start(nullptr);  // satır modu: kuyruk yok
    xTaskCreatePinnedToCore(vTask_Bridge, "Bridge_Task", 4096, nullptr, 5, nullptr, 0);
}

#endif  // AKS_S3_E22BRIDGE
