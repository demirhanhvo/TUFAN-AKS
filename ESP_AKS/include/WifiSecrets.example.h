#pragma once
// Wi-Fi TEST telemetri yolu ([env:esp32dev_wifi]) gizli ayarları — ŞABLON.
//
//   cp include/WifiSecrets.example.h include/WifiSecrets.h
//
// ve aşağıdaki değerleri doldur. include/WifiSecrets.h .gitignore'dadır;
// şifreleri bu ŞABLONA yazıp commit'leme.

// Telefon hotspot'u (2.4 GHz olmalı — ESP32 5 GHz ağları göremez).
#define WIFI_TEL_SSID     "hotspot-adi"
#define WIFI_TEL_PASSWORD "hotspot-sifresi"

// EMQX Cloud Serverless → Deployment "Overview": Address + "MQTT over TLS/SSL"
// portu (8883). Access Control → Authentication'da ESP32 için ayrı bir kimlik
// (tufan-aks), PC/logger için ayrı bir kimlik (tufan-pc) oluştur.
// DİKKAT: şifrede ters bölü (\) varsa burada \\ yazılmalı; yoksa C derleyicisi
// kaçış karakteri sanar ve broker "bad username or password" der.
#define MQTT_TEL_BROKER_URI "mqtts://xxxxxxxx.ala.eu-central-1.emqxsl.com:8883"
#define MQTT_TEL_USERNAME   "tufan-aks"
#define MQTT_TEL_PASSWORD   "mqtt-sifresi"

// Konu kökü: satırlar <kök>/tel, durum <kök>/status konusuna gider.
#define MQTT_TEL_TOPIC_BASE "tufan/aks"
