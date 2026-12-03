// THE SERVER MODULE'S WIRE HELPERS: bytes in and out, and how a place, a heading and a speed are packed.
// (src/server/: no engine, drawing, sound or socket types anywhere in this folder - docs/ARCHITECTURE.md
// "The server module".)
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vibe::server {

class Writer {
   public:
    explicit Writer(std::vector<uint8_t>& b) : b_(b) {}
    void u8(uint32_t v) { b_.push_back(uint8_t(v)); }
    void u16(uint32_t v) { u8(v); u8(v >> 8); }
    void u24(uint32_t v) { u8(v); u8(v >> 8); u8(v >> 16); }
    void u32(uint32_t v) { u16(v); u16(v >> 16); }
    void s16(int32_t v) { u16(uint32_t(v) & 0xFFFFu); }
    void s24(int32_t v) { u24(uint32_t(v) & 0xFFFFFFu); }
    void bytes(const uint8_t* p, size_t n) { b_.insert(b_.end(), p, p + n); }
    size_t size() const { return b_.size(); }

   private:
    std::vector<uint8_t>& b_;
};

// Reading never runs past the end: after that every value is 0 and ok() is false.
class Reader {
   public:
    Reader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    bool ok() const { return ok_; }
    size_t left() const { return ok_ ? n_ - at_ : 0; }
    uint32_t u8() { if (at_ + 1 > n_) { ok_ = false; return 0; } return p_[at_++]; }
    uint32_t u16() { const uint32_t a = u8(); return a | (u8() << 8); }
    uint32_t u24() { const uint32_t a = u16(); return a | (u8() << 16); }
    uint32_t u32() { const uint32_t a = u16(); return a | (u16() << 16); }
    int32_t s16() { return int32_t(int16_t(uint16_t(u16()))); }
    int32_t s24() { const uint32_t a = u24(); return int32_t(a << 8) >> 8; }
    void bytes(uint8_t* out, size_t n) { if (at_ + n > n_) { ok_ = false; std::memset(out, 0, n); return; } std::memcpy(out, p_ + at_, n); at_ += n; }

   private:
    const uint8_t* p_;
    size_t n_, at_ = 0;
    bool ok_ = true;
};

// A place: centimetres in 24 bits a coordinate (+-83 km: a chart keeps its coordinates under 16 km).
inline int32_t q_cm(float m) { return int32_t(std::clamp(std::lround(double(m) * 100.0), -8388607L, 8388607L)); }
inline float cm_m(int32_t c) { return float(c) * 0.01f; }
// A heading: 16 bits round the circle (0.0055 degrees). Back as -pi .. pi.
inline uint16_t q_yaw(float r) {
    constexpr float kTwoPi = 6.28318530718f;
    float y = std::fmod(r, kTwoPi);
    if (y < 0.0f) y += kTwoPi;
    return uint16_t(uint32_t(std::lround(y / kTwoPi * 65536.0f)) & 0xFFFFu);
}
inline float yaw_r(uint16_t q) {
    constexpr float kTwoPi = 6.28318530718f;
    const float y = float(q) / 65536.0f * kTwoPi;
    return y > 3.14159265f ? y - kTwoPi : y;
}
// A speed: cm/s in 16 bits (+-327 m/s).
inline int32_t q_speed(float v) { return int32_t(std::clamp(std::lround(double(v) * 100.0), -32767L, 32767L)); }

inline uint32_t fnv(const uint8_t* p, size_t n, uint32_t h = 2166136261u) {
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

}  // namespace vibe::server
