// SAHTE AKS — Arduino UNO
//
// Masada gerçek AKS yerine ESP32-S3 E22 köprüsüne ([env:esp32s3_e22bridge])
// bağlanır ve AKS'in E22'ye yazdığının AYNISINI yazar:
//
//   * "TEL,<18 alan>\r\n" (Telemetry::formatFrame ile aynı alan sırası),
//     9600 baud, saniyede 1 satır (LORA_TX_PERIOD_MS = 1000).
//   * Yalnız S3'ten 0xB0 heartbeat geldiği sürece gönderir ("link UP").
//     Son heartbeat'ten 9 sn sonra link DOWN (LINK_TIMEOUT_MS = 9000):
//     satırlar tampona yazılır; heartbeat dönünce her saniye canlı satıra
//     ek olarak 1 eski satır (REPLAY_BURST_PER_TICK = 1) yeniden gönderilir —
//     yeni seq, eski zaman damgası (AKS'teki gibi).
//
// Kablolama (ayrıntı: README.md):
//   UNO D3 (TX) ── 1 kΩ ──┬── S3 GPIO5 (RX)      UNO 5 V, S3 3.3 V:
//                         └── 2 kΩ ── GND        BÖLÜCÜSÜZ BAĞLAMA!
//   UNO D2 (RX) ───────────── S3 GPIO6 (TX)      (3.3 V UNO'ya doğrudan girer)
//   UNO GND ───────────────── S3 GND             ORTAK GND ŞART
//
//   Potansiyometre: uçlar UNO 5V ve GND, orta uç (silecek) A0.
//
// USB seri monitör (115200): gönderilen her satır ve link durumu.
//
// Veri SAHTEDİR. POT_HIZ 1 (varsayılan): hız A0'daki potansiyometreden
// (0 – HIZ_MAX km/h); motor devri/gerilimi, akım, çalışma modu ve sıcaklık
// hızdan türetilir, SoC akımla düşer. POT_HIZ 0: 120 sn'lik sürüş döngüsü
// (bekle → hızlan → seyir → yavaşla), pot gerekmez.
// SICAKLIK_TESTI 1 yapılırsa batarya sıcaklığı her döngüde 35 → 60 °C çıkar
// (web panelindeki 40/55 °C uyarısını denemek için).

#include <SoftwareSerial.h>

#define POT_HIZ 1
#define SICAKLIK_TESTI 0

static const uint8_t PIN_S3_RX = 2;  // S3 GPIO6'dan heartbeat
static const uint8_t PIN_S3_TX = 3;  // S3 GPIO5'e TEL (bölücü ile)
static const long S3_BAUD = 9600;    // E22BR_UART_BAUD = LORA_UART_BAUD
static const uint8_t PIN_POT = A0;   // potansiyometre orta ucu
static const float HIZ_MAX = 60.0f;  // pot sonuna kadar çevrilince km/h
static const float HIZ_OLU_BOLGE = 1.0f;  // bunun altı 0 km/h (bekleme)

static const uint8_t PROTOCOL_VERSION = 2;    // LORA_PROTOCOL_VERSION
static const uint8_t HEARTBEAT_BYTE = 0xB0;   // UKS_HEARTBEAT_BYTE
static const uint32_t TX_PERIOD_MS = 1000;    // LORA_TX_PERIOD_MS
static const uint32_t LINK_TIMEOUT_MS = 9000; // LINK_TIMEOUT_MS
static const uint8_t REPLAY_PER_TICK = 1;     // REPLAY_BURST_PER_TICK
static const uint8_t BUF_LEN = 30;            // ~30 sn kesinti (UNO RAM'i 2 KB)

SoftwareSerial s3(PIN_S3_RX, PIN_S3_TX);

// Bir TEL satırının ham değerleri (seq hariç; seq gönderirken verilir).
struct Sample {
  uint32_t tsMs;
  int16_t rpm;
  uint16_t motorVoltDeciV;
  uint16_t cellMaxDeciMv;
  uint16_t cellMinDeciMv;
  int8_t tempH;
  int8_t tempL;
  uint8_t sysState;  // 1 = deşarj, 2 = bekleme
  uint16_t packDeciV;
  int16_t currentCentiA;
  uint16_t socX100;
  uint16_t speedX10;
};

Sample buf[BUF_LEN];
uint8_t bufHead = 0;  // en eski
uint8_t bufCount = 0;
uint32_t bufDropped = 0;

uint32_t seq = 0;
uint32_t rxBytes = 0;   // S3'ten gelen tüm baytlar (kablo teşhisi)
uint32_t rxOther = 0;   // 0xB0 olmayanlar (baud/seviye/gürültü)
uint8_t lastOther = 0;
uint32_t lastHbMs = 0;
bool hbSeen = false;
bool lastLinkUp = false;
uint32_t nextTxMs = 0;
float socPct = 90.0f;

bool linkUp(uint32_t now) {
  return hbSeen && (now - lastHbMs) < LINK_TIMEOUT_MS;
}

// Potansiyometreden hız: 8 okumanın ortalaması (titremeyi azaltır).
float potSpeed() {
  uint16_t sum = 0;
  for (uint8_t i = 0; i < 8; i++) sum += analogRead(PIN_POT);
  const float spd = (sum / 8.0f) / 1023.0f * HIZ_MAX;
  return spd < HIZ_OLU_BOLGE ? 0.0f : spd;
}

Sample makeSample(uint32_t now) {
  const float t = now / 1000.0f;
  const float phase = fmod(t, 120.0f);  // SICAKLIK_TESTI de kullanır
  (void)phase;  // POT_HIZ 1 ve SICAKLIK_TESTI 0 iken kullanılmaz
  float spd = 0;
#if POT_HIZ
  spd = potSpeed();
#else
  // 120 sn'lik döngü: 0-10 bekle, 10-40 hızlan, 40-90 seyir, 90-110 yavaşla.
  if (phase >= 10 && phase < 40) spd = (phase - 10) / 30.0f * 45.0f;
  else if (phase >= 40 && phase < 90) spd = 45.0f + 3.0f * sin(phase / 3.0f);
  else if (phase >= 90 && phase < 110) spd = 45.0f * (1.0f - (phase - 90) / 20.0f);
#endif

  const float noise = random(0, 150) / 100.0f;
  const float cur = spd > 0 ? -(8.0f + spd * 0.25f + noise) : -(0.2f + noise / 7.5f);
  socPct -= (-cur) / 100.0f / 36.0f;  // 100 Ah paket, 1 sn'lik adım
  if (socPct < 10.0f) socPct = 90.0f;
  const float cell = 3.2f + socPct / 1000.0f;

  Sample s;
  s.tsMs = now;
  s.rpm = (int16_t)(spd * 10.3f);
  s.motorVoltDeciV = (uint16_t)(780 - spd);
  s.cellMaxDeciMv = (uint16_t)((cell + 0.006f) * 10000.0f);
  s.cellMinDeciMv = (uint16_t)((cell - 0.006f) * 10000.0f);
#if SICAKLIK_TESTI
  s.tempH = (int8_t)(35 + (25.0f * phase) / 120.0f);
#else
  s.tempH = (int8_t)(33 + spd / 20.0f);
#endif
  s.tempL = 30;
  s.sysState = spd > 0 ? 1 : 2;
  s.packDeciV = (uint16_t)((76.0f + socPct / 20.0f) * 10.0f);
  s.currentCentiA = (int16_t)(cur * 100.0f);
  s.socX100 = (uint16_t)(socPct * 100.0f);
  s.speedX10 = (uint16_t)(spd * 10.0f);
  return s;
}

// Telemetry::formatFrame ile aynı sıra:
// TEL,ver,seq,rpm,motorVoltDeciV,motorErr,motorValid,motorTimeout,
// cellVMax,cellVMin,tempH,tempL,sysState,packV,current,soc,bmsValid,tsMs,spdX10
void sendLine(const Sample& s, bool replay) {
  char line[128];
  const int n = snprintf(line, sizeof(line),
                         "TEL,%u,%lu,%d,%u,0,1,0,%u,%u,%d,%d,%u,%u,%ld,%u,1,%lu,%u\r\n",
                         PROTOCOL_VERSION, (unsigned long)seq, s.rpm, s.motorVoltDeciV,
                         s.cellMaxDeciMv, s.cellMinDeciMv, s.tempH, s.tempL, s.sysState,
                         s.packDeciV, (long)s.currentCentiA, s.socX100,
                         (unsigned long)s.tsMs, s.speedX10);
  if (n <= 0 || n >= (int)sizeof(line)) return;  // kesik satır gönderilmez
  s3.write((const uint8_t*)line, n);
  seq++;
  Serial.print(replay ? F("REPLAY ") : F("TX     "));
  Serial.print(line);
}

void bufPush(const Sample& s) {
  if (bufCount == BUF_LEN) {  // dolu: en eskiyi at
    bufHead = (bufHead + 1) % BUF_LEN;
    bufCount--;
    bufDropped++;
  }
  buf[(bufHead + bufCount) % BUF_LEN] = s;
  bufCount++;
}

bool bufPop(Sample* out) {
  if (bufCount == 0) return false;
  *out = buf[bufHead];
  bufHead = (bufHead + 1) % BUF_LEN;
  bufCount--;
  return true;
}

void setup() {
  Serial.begin(115200);
  s3.begin(S3_BAUD);
  // SoftwareSerial RX pinine UNO'nun dahili 5 V pull-up'ını açar; bu hat
  // S3 GPIO6'ya doğrudan bağlı olduğundan S3 kapalıyken/boot'ta pinine 5 V
  // yürür. Pull-up kapatılır (pin INPUT kalır); hattı S3'ün TX'i sürer.
  digitalWrite(PIN_S3_RX, LOW);
  randomSeed(analogRead(A5));  // A5 boşta (A0'da pot var)
  Serial.println(F("SAHTE AKS (UNO) - TEL 9600 baud D3, heartbeat D2. Veri SAHTE."));
#if POT_HIZ
  Serial.println(F("Hiz A0'daki potansiyometreden (0-60 km/h)"));
#endif
#if SICAKLIK_TESTI
  Serial.println(F("SICAKLIK_TESTI acik: sicaklik 35 -> 60 C"));
#endif
  Serial.println(F("S3 heartbeat bekleniyor..."));
  nextTxMs = millis() + TX_PERIOD_MS;
}

void loop() {
  while (s3.available()) {
    const uint8_t b = (uint8_t)s3.read();
    rxBytes++;
    if (b == HEARTBEAT_BYTE) {
      lastHbMs = millis();
      hbSeen = true;
    } else {
      rxOther++;
      lastOther = b;
    }
  }

  const uint32_t now = millis();
  const bool up = linkUp(now);
  if (up != lastLinkUp) {
    lastLinkUp = up;
    Serial.println(up ? F("LINK UP (heartbeat var)")
                      : F("LINK DOWN (9 sn heartbeat yok) -> tampona yaziliyor"));
  }

  if ((int32_t)(now - nextTxMs) < 0) return;
  nextTxMs += TX_PERIOD_MS;

  const Sample s = makeSample(now);
  if (!up) {
    bufPush(s);
    Serial.print(F("TAMPON "));
    Serial.print(bufCount);
    Serial.print('/');
    Serial.print(BUF_LEN);
    Serial.print(F(" atilan "));
    Serial.print(bufDropped);
    Serial.print(F(" | S3'ten bayt="));
    Serial.print(rxBytes);
    Serial.print(F(" B0-olmayan="));
    Serial.print(rxOther);
    if (rxOther) {
      Serial.print(F(" son=0x"));
      Serial.print(lastOther, HEX);
    }
    Serial.println();
    return;
  }
  sendLine(s, false);
  Sample old;
  for (uint8_t i = 0; i < REPLAY_PER_TICK && bufPop(&old); i++) sendLine(old, true);
}
