#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// TelLineAssembler — E22 köprüsü ([env:esp32s3_e22bridge]) için UART bayt
// akışından tam "TEL,..." satırları çıkaran SAF toplayıcı (donanım/FreeRTOS
// bağımlılığı yok; native test: test/test_native_e22_bridge).
//
// Neden: köprü modunda S3, AKS anakartındaki E22 LoRa modülünün YERİNE takılır.
// AKS firmware'i değişmeden E22'ye ne yazıyorsa S3 onu okur:
//   * TEL satırları  — "TEL,<18 alan>\r\n" (Telemetry::sendStatus / formatFrame)
//   * E22 ayar komutları — boot'ta ve link uzun süre DOWN kalınca LoraLink
//     M0/M1'i ayar moduna alıp 0xC0/0xC1/0xC2 ikili komutları yollar. Bunlar
//     TEL değildir; toplayıcı onları satır başındaki çöp olarak atar.
//
// Kural: '\n' satırı bitirir. Satırın İÇİNDE son "TEL," başlangıcından
// itibareni alınır (önündeki ikili çöp atılır), '\r' atılır ve doğrulanır:
// tam 19 alan, 2..19. alanlar işaretli tam sayı. Geçerliyse satır CRLF ile
// normalize edilip seq (3. alan) ile birlikte döner. Satır `LineMax`'i
// aşarsa bir sonraki '\n'e kadar her şey atılır ve satır BAD sayılır
// (kesik satır yayınlamaktansa hiç yayınlamamak — TelLineRing ile aynı ilke).
template <size_t LineMax>
class TelLineAssembler {
   public:
    static_assert(LineMax >= 16, "LineMax cok kucuk");

    enum class Result : uint8_t { NONE, LINE, BAD };

    struct Line {
        char text[LineMax + 1];  // CRLF dahil, NUL ile biten
        size_t len;              // CRLF dahil, NUL hariç
        uint32_t seq;
    };

    // Bir bayt besler. LINE dönerse `*out` doldurulmuştur.
    Result feed(uint8_t b, Line* out) {
        if (b == '\n') {
            const bool overflow = overflow_;
            const size_t n = len_;
            len_ = 0;
            overflow_ = false;
            if (overflow) return Result::BAD;
            if (n == 0) return Result::NONE;  // boş satır ("\r\n\r\n")
            return finish(n, out);
        }
        if (overflow_) return Result::NONE;
        if (b == '\r') return Result::NONE;
        if (len_ >= sizeof(buf_)) {
            overflow_ = true;
            len_ = 0;
            return Result::NONE;
        }
        buf_[len_++] = static_cast<char>(b);
        return Result::NONE;
    }

   private:
    // TEL satırı CRLF hariç en fazla LineMax-2 karakter olabilir.
    static constexpr size_t kBodyMax = LineMax - 2;
    // İkili ayar komutu çöpü + bir satır sığsın diye ham tampon biraz geniş.
    char buf_[LineMax + 32] = {};
    size_t len_ = 0;
    bool overflow_ = false;

    Result finish(size_t n, Line* out) {
        // Son "TEL," başlangıcını bul (önündeki ikili çöp atılır).
        size_t start = n;
        for (size_t i = 0; i + 4 <= n; ++i) {
            if (buf_[i] == 'T' && buf_[i + 1] == 'E' && buf_[i + 2] == 'L' &&
                buf_[i + 3] == ',') {
                start = i;
            }
        }
        if (start == n) return Result::BAD;
        const size_t bodyLen = n - start;
        if (bodyLen > kBodyMax) return Result::BAD;
        const char* body = buf_ + start;

        // 19 alan: "TEL" + 18 işaretli tam sayı.
        int fields = 1;
        uint32_t seq = 0;
        bool seqOk = false;
        size_t i = 4;  // "TEL," sonrası
        while (true) {
            const size_t fStart = i;
            if (i < bodyLen && body[i] == '-') ++i;
            const size_t digitsStart = i;
            uint64_t v = 0;
            while (i < bodyLen && body[i] >= '0' && body[i] <= '9') {
                v = v * 10u + static_cast<uint64_t>(body[i] - '0');
                if (v > 0xFFFFFFFFull) return Result::BAD;
                ++i;
            }
            if (i == digitsStart) return Result::BAD;  // boş alan / sayı değil
            ++fields;
            if (fields == 3) {  // seq
                if (body[fStart] == '-') return Result::BAD;
                seq = static_cast<uint32_t>(v);
                seqOk = true;
            }
            if (i == bodyLen) break;
            if (body[i] != ',') return Result::BAD;
            ++i;
        }
        if (fields != 19 || !seqOk) return Result::BAD;

        std::memcpy(out->text, body, bodyLen);
        out->text[bodyLen] = '\r';
        out->text[bodyLen + 1] = '\n';
        out->text[bodyLen + 2] = '\0';
        out->len = bodyLen + 2;
        out->seq = seq;
        return Result::LINE;
    }
};
