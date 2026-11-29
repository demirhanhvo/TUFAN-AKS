# Wi-Fi Telemetri — TEST Yolu

> **Yarış kanalı değildir.** Resmi telemetri kanalı LoRa'dır (yönetmelik 9.2).
> Bu yol yalnız test/pit içindir ve ayrı bir build ortamıyla
> (`esp32dev_wifi`) derlenir. Yarış build'inde (`esp32dev`) Wi-Fi kodu
> **hiç derlenmez/linklenmez**. Yarışta kullanılacaksa önce sağlamlaştırılmalı
> ve 9.2 uygunluğu teyit edilmelidir.

## Mimari

```
CAN_Task ──xQueueOverwrite──> TEL_sensorDataQueue ──peek──> LoRa_Task   (değişmedi)
                                                   └─peek──> WiFi_Task   (core 1, prio 1)
WiFi_Task (5 Hz): SysStateDerive + sanitize (LoRa ile aynı)
                  → Telemetry::formatFrame → aynı 19 alanlı "TEL,2,..." satırı
                  ├─> TelLineRing (son 150 satır) ──> HTTP  GET /telemetry.csv?since=<seq>
                  └─> esp_mqtt_client_enqueue ──> EMQX Cloud (TLS) <kök>/tel
```

- Satır formatı LoRa ile **birebir aynıdır** (ortak `Telemetry::formatFrame`).
  Wi-Fi yolunun kendi `seq` sayacı vardır; LoRa seq'i ile karıştırılmamalıdır.
- Wi-Fi yolu `TEL_sensorDataQueue`'yu yalnız `xQueuePeek` ile okur. VCU/FAULT
  kararlarına ve LoRa yoluna hiçbir şekilde girmez.
- Wi-Fi sürücüsü, lwIP, MQTT ve httpd task'ları core 1'dedir
  (`sdkconfig.esp32dev_wifi`). CAN/LoRa/HMI core 0'dadır ve Wi-Fi tarafından
  preempt edilmez. VCU (core 1, prio 10), Wi-Fi sürücüsünün (prio 23) kısa
  kesintilerini görebilir; bench'te ölçülmelidir.
- `WiFi_Task` ağ G/Ç'si yapmaz: MQTT'ye `enqueue` eder (gönderimi MQTT task'ı
  yapar), HTTP'ye ring'den kopyalanır. Böylece task watchdog'u ağ
  gecikmesinden etkilenmez. Hiçbir Wi-Fi hatası aracı reboot ettirmez
  (`ESP_ERROR_CHECK` yok).
- Bölüm tablosu: Wi-Fi + TLS + MQTT 1 MB'a sığmadığı için bu ortam 1.5 MB'lık
  tek-app bölümü (`partitions_singleapp_large.csv`) kullanır. Normal firmware'i
  geri yüklemek tabloyu da geri yazar.

## ESP32-S3 test kartı (`esp32s3_wifitest`)

Wi-Fi testleri araç anakartı yerine bir **ESP32-S3 geliştirme kartında**
(DevKitC-1 vb.) yapılır. S3 build'i araç firmware'i **değildir**:

| | Araç (`esp32dev`, `esp32dev_wifi`) | Test kartı (`esp32s3_wifitest`) |
|---|---|---|
| Çip | ESP32 (Xtensa LX6, 2 çekirdek) | ESP32-S3 (Xtensa LX7, 2 çekirdek) |
| Giriş noktası | `src/main.cpp` | `src/s3_wifitest_main.cpp` (`main.cpp` derlenmez — `src/CMakeLists.txt`) |
| Veri kaynağı | CAN_Task (BMS + motor, TJA1050) | `Sim_Task` → `TelSimulator` (**sahte** veri) |
| Wi-Fi yolu | `wifi_telemetry.cpp` | **aynı dosya** (formatFrame, ring, HTTP, MQTT) |
| LoRa / Nextion / röle | var | yok |

Neden ayrı giriş noktası: S3'te ESP32'nin GPIO 22–25'i hiç yoktur, 26–32
dahili flash'a ayrılmıştır (çoğu modülde 33–37 de PSRAM'e). AKS pinleri
(LoRa M0=IO25, M1=IO26, Nextion IO32/33, röle SPI IO23...) S3'te
derlenmez/çalışmaz. S3'e hiçbir kablo bağlanmaz; yalnız USB.

Sahte veri (`lib/WifiTelemetry/TelSimulator.h`, testi
`test/test_native_wifi_sim`): 120 sn'lik döngü — bekleme (0 km/h,
−0,3 A) → hızlanma (0→45 km/h, −55 A'e kadar) → seyir (40–50 km/h,
−12..−20 A) → rejeneratif fren (+8 A) → bekleme. 24S LFP paket (76,8 V
nominal, 100 Ah): SoC akımın integraliyle düşer, gerilim SoC'ye ve yük
altındaki çökmeye göre değişir, sıcaklık yükle ısınır. Tüm değerler
UKS'in `Decode_Line` aralık kontrollerinden geçer (testle doğrulanır).
`sysState` araçtaki gibi akımdan türetilir. Durum JSON'unda `"sim":true`
yazar; PC sayfası "SAHTE VERİ (S3 simülatör)" gösterir.

Kurulum: `include/WifiSecrets.h` aynı dosyadır. Yükleme:
`LC_ALL=C.UTF-8 pio run -e esp32s3_wifitest --target upload` — kartın
**"UART"/"COM"** yazan USB portunu kullanın (seri log oradan gelir).
Flash 4 MB varsayılır, daha büyük flash'lı kartlarda da çalışır. Gerçek CAN
verisiyle test istenirse S3'e bir 3,3 V CAN transceiver (ör. SN65HVD230)
bağlanıp S3'te var olan pinler seçilmelidir — bu yapılmadı.

## ESP32-S3 E22 köprüsü (`esp32s3_e22bridge`) — LoRa çalışmazsa yedek yol

LoRa (E22, 433 MHz) hedef menzilde çalışmazsa kullanılacak yedek yol. S3,
AKS anakartındaki **E22 modülünün yerine** onun yuvasına bağlanır;
**AKS firmware'i değişmez** (yarış build'i `esp32dev` olduğu gibi kalır).

```
AKS ESP32 ──UART2 9600, IO16──> S3 GPIO5 ── TEL satırları ──> Wi-Fi (HTTP + MQTT)
AKS ESP32 <──UART2, IO17─────── S3 GPIO6 ── 0xB0 heartbeat (yukarı yol hazırken)
AKS IO35 (AUX) <─────────────── S3 GPIO7 = 1 ("modül hazır")
```

| E22 yuvası | AKS pini | S3 (DevKitC-1) |
|---|---|---|
| RXD (AKS'in gönderdiği) | IO16 | **GPIO5** (UART1 RX) |
| TXD (AKS'e giden) | IO17 | **GPIO6** (UART1 TX) |
| AUX | IO35 | **GPIO7** (çıkış, sürekli 1) |
| M0 / M1 | IO25 / IO26 | bağlanmaz |
| GND | — | **GND — ortak olmalı** |
| VCC | — | bağlanmaz: S3'ü ayrı 5 V ile (12→5 V buck / powerbank) besleyin |

İki taraf da 3,3 V lojik — seviye dönüştürücü gerekmez. Wi-Fi TX tepeleri
(~300–500 mA) E22 yuvasının beslemesinden çekilmesin diye S3 ayrı beslenir.
Pinler `include/SystemConfig.h` "E22 KÖPRÜSÜ" bölümünde (`E22BR_*`).

Davranış (AKS kodu değişmeden, LoRa'daki gibi):

- **Heartbeat:** AKS (`UplinkScheduler`) yalnız 0xB0 aldığı sürece "link UP"
  sayıp TEL yollar. Köprü Wi-Fi hazırken saniyede bir 0xB0 verir
  (`E22BR_HB_REQUIRE_MQTT=1` ile MQTT de bağlı olmalı).
- **Kopukluk:** Wi-Fi koparsa heartbeat kesilir → AKS ~9 sn sonra link DOWN
  der, satırları `OfflineBuffer`'a yazar; Wi-Fi dönünce heartbeat başlar ve
  AKS biriken satırları **replay** eder → veri kaybolmaz.
- **Kopukluğun ilk ~9 sn'si (S3 geri gönderimi):** AKS link DOWN demeden önce
  ~9 sn daha canlı satır yollar; o sırada S3'ün interneti yoktur. Satırlar
  `TelLineRing`'e girer; `TelUplinkCursor` buluta verilen son seq'i izler ve
  MQTT dönünce ring'de olup verilmemiş satırları sırayla yollar
  (`/status` → `mqttResent`). Ring'den düşmüş satırlar `mqttDrops`'a eklenir.
  Sınır: kopuş fark edilmeden önce QoS 0 ile "verildi" sayılan satırlar geri
  gelmez (mobil veride ölü soket penceresi).
- **E22 ayar komutları:** AKS boot'ta (ve uzun DOWN'da) E22'yi ayarlamaya
  çalışır; köprü cevap vermez → AKS logunda E22 ayar hatası görünür
  (zararsız), ikili komut baytları köprüde çöp olarak atılır.
- **Hız:** AKS LoRa'ya 1 Hz yollar (`LORA_TX_PERIOD_MS`), bu yolda da veri
  **1 Hz**'tir (S3 simülatöründe 5 Hz'ti). LoRa zamanlamasına dokunulmadı.
- **Sahte veri YOK:** `/status` → `"sim":false,"mode":"e22bridge"` ve köprü
  sayaçları (`aksLines`, `aksBad`, `aksLastMsAgo`, `hbSent`, `hbOn`,
  `uartBytes`). `aksLastMsAgo` = -1 ise AKS'ten hiç satır gelmemiştir
  (kablo / GND / baud kontrol).

Yükleme: `LC_ALL=C.UTF-8 pio run -e esp32s3_e22bridge --target upload`
(sdkconfig `esp32s3_wifitest` ile ortak). PC tarafı (logger, sayfa,
TUFAN-monitor) aynen kullanılır.

## PC tarafı: kayıt ve arayüz

```
EMQX ──> logger.py (TUFAN-UKS-TELEMETRY/pc/wifi-telemetri)
             ├─ logs/wifi_*.csv          kalıcı kayıt
             └─ http://<pc>:8080         kayıtlı verinin web adresi
                  ├─ /                   canlı sayfa (geçmiş + canlı)
                  └─ /api/lines?since=   ──> TUFAN-monitor --port WIFI (UKS arayüzü)
```

Ayrıntı: `TUFAN-UKS-TELEMETRY/pc/wifi-telemetri/README.md` ve
TUFAN-monitor README "Wi-Fi TEST kaynağı". Monitor bu kaynakla yazdığı
dosyalara `_WIFI` ekler; jüri kaydıyla karışmaz.

## HTTP uç noktaları (ESP32 ile aynı ağdayken)

| İstek | Yanıt |
|---|---|
| `GET /telemetry.csv` | son 20 satır |
| `GET /telemetry.csv?since=N` | seq > N olan satırlar; ESP32 yeniden başladıysa (N > en yeni) tüm tampon |
| `GET /status` | JSON: ip, rssi, mqtt, lastSeq, uptimeMs, mqttDrops, sim |
| `GET /` | kısa açıklama |

CORS açıktır (`Access-Control-Allow-Origin: *`); kimlik doğrulama **yoktur**.
Hotspot'a bağlanan herkes okuyabilir.

## MQTT

- `<MQTT_TEL_TOPIC_BASE>/tel`: her mesaj bir TEL satırıdır (CRLF'siz), QoS 0.
- `<MQTT_TEL_TOPIC_BASE>/status`: 10 sn'de bir durum JSON'u (retained). Kopunca
  LWT `{"online":false}` yayınlanır.
- Kopukluk sırasında en fazla ~8 KB satır outbox'ta bekler, fazlası düşer
  (`mqttDrops`). Outbox'ta 30 sn'den uzun bekleyen mesaj sessizce silinir
  (sayaca yansımaz); gönderim döngüsü 50 ms (bkz. "Bilinen riskler").

## Kurulum

1. `cp ESP_AKS/include/WifiSecrets.example.h ESP_AKS/include/WifiSecrets.h`
   ve değerleri doldur (dosya `.gitignore`'dadır).
   - Hotspot **2.4 GHz** olmalı, WPA2.
   - Broker: EMQX Cloud Serverless (ücretsiz kota; HiveMQ'nun ücretsiz planı
     artık açılamıyor). Access Control → Authentication: ESP32 için
     `tufan-aks`, PC/logger için `tufan-pc` ayrı kimlikler.
   - Şifrede ters bölü (`\`) varsa `WifiSecrets.h` içinde `\\` yazılmalı.
2. Derle ve yükle:
   ```
   cd ESP_AKS
   LC_ALL=C.UTF-8 pio run -e esp32dev_wifi --target upload
   LC_ALL=C.UTF-8 pio device monitor
   ```
   Seri logda `Hotspot'a baglandi — IP ...` ve `MQTT broker'a baglandi` görülmeli.
   (Test kartı için `-e esp32s3_wifitest`; bkz. yukarıdaki S3 bölümü.)
3. PC: `TUFAN-UKS-TELEMETRY/pc/wifi-telemetri` içinde `python logger.py`
   → tarayıcıda `http://localhost:8080`; UKS arayüzü için
   `python monitor.py --port WIFI` (bkz. oradaki README).
4. Bitince normal firmware'e dön: `LC_ALL=C.UTF-8 pio run -e esp32dev --target upload`

## Ayarlar (`include/SystemConfig.h`)

`WIFI_TEL_PERIOD_MS` (200), `WIFI_TEL_RING_LINES` (150),
`WIFI_TEL_RECONNECT_MS` (5000), `WIFI_TEL_STATUS_PERIOD_MS` (10000),
`WIFI_TEL_MAX_TX_POWER_QDBM` (52 = 13 dBm), `TASK_PRIORITY_WIFI` (1).

## Bilinen riskler / doğrulanmadı

- `esp32s3_wifitest` S3 kartında çalıştı (hotspot'a bağlandı, logger +
  sayfa + monitor veri aldı).
- Bulut üzerinden uçtan uca (2026-11-29): gerçek AKS (masa) → S3 köprü →
  EMQX Cloud → logger, 139 satır, kayıp/bozuk 0 (S3 USB beslemeli). S3 AKS
  5V'undan beslenince de yeniden başlamadı.
- **MQTT gönderim hızı (düzeltildi):** ESP-IDF MQTT istemcisi kuyruktaki
  (enqueue) mesajlardan her döngüde yalnız birini gönderir; gelen veri
  yokken döngü `CONFIG_MQTT_POLL_READ_TIMEOUT_MS` (varsayılan 1000 ms) kadar
  bekler → en fazla ~1 mesaj/sn. Fazlası kuyrukta birikir ve 30 sn sonra
  (`CONFIG_MQTT_OUTBOX_EXPIRED_TIMEOUT_MS`) **sessizce silinir**
  (`mqttDrops` artmaz). Köprüde AKS replay yaparken (~1,5 satır/sn) her 3
  satırdan 1'i kayboldu; `esp32dev_wifi` (5 Hz) ve `esp32s3_wifitest` de
  etkilenirdi. Wi-Fi sdkconfig'lerinde bu süre **50 ms**'ye indirildi
  (`CONFIG_MQTT_USE_CUSTOM_CONFIG=y`); S3 simülatörüyle 5 Hz EMQX üzerinden
  30 sn'de 149 satır, kayıp 0 ölçüldü. Köprüde AKS replay'i yeni ayarla
  ölçüldü: hotspot 52 sn kapatıldı, 53 replay satırı kayıpsız. Yarış
  build'i (`esp32dev`) etkilenmez.
- **Kesintinin ilk ~9 sn'si (düzeltildi):** S3 geri gönderimi öncesi her
  kesintide ~9 satır bulutta eksikti (seq 318–326). Geri gönderimle
  (2026-11-29 18:16, hotspot ~4 dk kapalı) seq 1423–1431 buluta ulaştı,
  `mqttResent`=21, `mqttDrops`=0. Tek eksik seq 1432: UART'ta bozuk geldi
  (`aksBad`=1), geri gönderimle ilgisiz.
- `esp32s3_e22bridge` gerçek AKS kartıyla **masada** denendi (CAN'a bağlı
  değil): AKS satırları bozuksuz, seq boşluğu yok, heartbeat ile link UP;
  logger + sayfa + monitor aldı. Değerler 0'dı (CAN'da BMS/motor yok →
  geçerlilik bayrakları 0, doğru davranış). **Araçta CAN bağlıyken ve S3
  AKS 5V'undan beslenirken denenmedi.** Masa testinde AKS açılıştan ~25 sn
  sonra bir kez yeniden başlamış görünüyor (seq 27 → 0); elle reset mi,
  kendiliğinden mi doğrulanmadı — AKS seri logundan `RESET SEBEBI` bakılmalı.
- Gecikme (köprü, 1 Hz, 3 dk): S3'te Wi-Fi güç tasarrufu kapalıyken
  (`WIFI_TEL_DISABLE_POWER_SAVE`, yalnız S3 build'leri) ve logger 0,2 sn
  çekerken varış aralığı p90 1,87 → 1,21 sn, en uzun boşluk 23,5 → 2,5 sn.
  Kalan ~2 sn'lik tek tük gecikmeler büyük olasılıkla telefon hotspot'unun
  güç tasarrufundan.
- Masada S3 USB'den beslenirken AKS 5V'u S3'ün 5V pinine **bağlanmamalı**
  (DevKitC'de 5V pini ile USB VBUS arasında diyot yok). Araçta (USB yok)
  AKS 5V'undan beslenebilir; 5V regülatöründe ≥1 A pay ve S3 5V–GND'ye
  220–470 µF önerilir.

- Wi-Fi TX akım tepeleri (~250–400 mA) AKS beslemesinde **brownout**
  yaratabilir. TX gücü 13 dBm'e kısıldı; boot logundaki `RESET SEBEBI`
  izlenmeli.
- TLS el sıkışması core 1'de birkaç yüz ms CPU kullanır. VCU döngü süresi ve
  `Stack HWM` logları bench'te kontrol edilmeli.
- Heap: statik RAM 69.7 KB'tan 112 KB'a çıktı. `WiFi_Task` 30 sn'de bir boş
  heap/min heap loglar.
