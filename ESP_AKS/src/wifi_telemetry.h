#pragma once

// Wi-Fi TEST telemetri yolu — yalnız WIFI_TELEMETRY_ENABLED=1 ([env:esp32dev_wifi]).
// Bkz. SystemConfig.h "Wi-Fi TEST telemetri yolu" ve
// Documents/WIFI_TELEMETRI_TEST.md.

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

// Wi-Fi task'ını (core 1, TASK_PRIORITY_WIFI) başlatır. `telemetryQueue`
// CAN task'inin xQueueOverwrite ettiği tek elemanlı TelemetryData kuyruğudur;
// Wi-Fi yolu ondan YALNIZ xQueuePeek ile okur (LoRa/VCU ile aynı desen).
// Hiçbir hata aracı durdurmaz/yeniden başlatmaz: init başarısızsa task
// loglayıp telemetrisiz bekler.
void WifiTelemetry_start(QueueHandle_t telemetryQueue);

// --- Satır modu (yalnız [env:esp32s3_e22bridge]) ---------------------------
// WifiTelemetry_start(nullptr) ile başlatılır (kuyruk yok). Hazır bir TEL
// satırını (CRLF dahil, `len` NUL hariç, en fazla LORA_TEL_FRAME_MAX_BYTES)
// HTTP ring'ine ve MQTT'ye verir; `seq` satırın kendi seq alanıdır. seq
// geriye giderse (kaynak yeniden başladı) HTTP tamponu sıfırlanır.
// Engellemez (ağ G/Ç'si MQTT/httpd task'larında). false: alınamadı.
#include <cstddef>
#include <cstdint>
bool WifiTelemetry_pushLine(const char* line, size_t len, uint32_t seq);
bool WifiTelemetry_isWifiUp();
bool WifiTelemetry_isMqttUp();
// /status JSON'una eklenecek parça (",\"anahtar\":değer..." biçiminde, baştaki
// virgül dahil) üreten fonksiyon; dönüş yazılan bayt (snprintf gibi).
void WifiTelemetry_setStatusExtra(int (*fn)(char*, size_t));
