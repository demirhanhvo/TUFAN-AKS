# Sahte AKS (Arduino UNO)

Masada gerçek AKS yokken ESP32-S3 E22 köprüsüne (`esp32s3_e22bridge`)
veri vermek için. UNO, AKS'in E22'ye yazdığının aynısını yazar: 19 alanlı
`TEL,...` satırı, 9600 baud, saniyede 1 satır. Yalnız S3'ten 0xB0
heartbeat gelirken gönderir. Heartbeat 9 sn kesilirse satırları biriktirir
(en fazla 30), heartbeat dönünce her saniye 1 eskiyi de yeniden yollar.
Veri **sahtedir**: hız A0'daki potansiyometreden gelir (0–60 km/h);
motor devri/gerilimi, akım, çalışma modu ve sıcaklık hızdan türetilir,
SoC akımla düşer. `.ino`'da `#define POT_HIZ 0` yapılırsa pot yerine
120 sn'lik sürüş döngüsü kullanılır.

## Kablolama

UNO 5 V, S3 3,3 V çalışır ve S3 pinleri 5 V'a dayanıklı **değildir**:
UNO → S3 hattında gerilim bölücü şart.

```
UNO D3 (TX) ── 1 kΩ ──┬── S3 GPIO5 (RX)      ~3,3 V
                      └── 2 kΩ ── GND
UNO D2 (RX) ───────────── S3 GPIO6 (TX)      3,3 V UNO'da "1" okunur
UNO GND ───────────────── S3 GND             ortak GND şart
```

Potansiyometre (10 kΩ civarı, değeri önemli değil): bir ucu **5V**, diğer
ucu **GND**, orta ucu **A0**. Ters takılırsa hız ters döner (sağa
çevirince azalır); uçları değiştirmek yeter.

2 kΩ yoksa 1 kΩ + 2,2 kΩ (≈3,4 V) ya da 10 kΩ + 20 kΩ da olur. S3 GPIO7
(AUX) bağlanmaz. İki kart da kendi USB'sinden beslenir.

D2 ↔ GPIO6 hattında: S3'ün 3,3 V'u UNO'da "1" okunur (eşik 0,6 × 5 V =
3,0 V; pay ~0,3 V, kısa kabloda yeterli). Sketch, SoftwareSerial'ın D2'de
açtığı 5 V dahili pull-up'ı kapatır; yoksa S3 kapalıyken/boot'ta GPIO6'ya
5 V yürürdü. İstenirse bu hatta ek güvenlik için seri 1 kΩ konabilir.

## Yükleme

Arduino IDE: `sahte_aks_uno.ino`'yu aç, kart **Arduino Uno**, yükle.
PlatformIO:

```bash
cd ESP_AKS/tools/sahte_aks_uno
LC_ALL=C.UTF-8 pio run -t upload
LC_ALL=C.UTF-8 pio device monitor -b 115200
```

Sıcaklık uyarısını denemek için `.ino`'da `#define SICAKLIK_TESTI 1`
(sıcaklık her 120 sn'de 35 → 60 °C).

## Kontrol

- UNO seri monitörü (115200): `LINK UP (heartbeat var)` ve `TX TEL,...`
  satırları. Hep `TAMPON ...` yazıyorsa S3'ten heartbeat gelmiyor
  (S3 Wi-Fi'ye bağlı mı, D2 ↔ GPIO6 kablosu, GND).
- S3 seri logu: `AKS satir=... bozuk=0`. `son_satir=HIC YOK` ise D3 →
  bölücü → GPIO5 hattına ve GND'ye bak; `bozuk` artıyorsa baud/kablo.
- Web paneli: veri saniyede 1 satır akar, "SAHTE VERİ" rozeti **çıkmaz**
  (S3 satırın sahte olduğunu bilemez).
