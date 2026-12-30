// Four floats at a time: NEON on the headset, SSE on the desktop preview. Just the handful of
// operations the water passes need, so the same loop body compiles for both.
#pragma once
#include <cstdint>
#include <cstring>

#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
struct V4 { float32x4_t v; };
struct M4 { uint32x4_t m; };
inline V4 vload(const float* p) { return {vld1q_f32(p)}; }
inline void vstore(float* p, V4 a) { vst1q_f32(p, a.v); }
inline V4 vset(float x) { return {vdupq_n_f32(x)}; }
inline V4 operator+(V4 a, V4 b) { return {vaddq_f32(a.v, b.v)}; }
inline V4 operator-(V4 a, V4 b) { return {vsubq_f32(a.v, b.v)}; }
inline V4 operator*(V4 a, V4 b) { return {vmulq_f32(a.v, b.v)}; }
inline V4 operator/(V4 a, V4 b) { return {vdivq_f32(a.v, b.v)}; }
inline V4 vmin(V4 a, V4 b) { return {vminq_f32(a.v, b.v)}; }
inline V4 vmax(V4 a, V4 b) { return {vmaxq_f32(a.v, b.v)}; }
inline V4 vsqrt(V4 a) { return {vsqrtq_f32(a.v)}; }
inline V4 vabs(V4 a) { return {vabsq_f32(a.v)}; }
inline M4 operator>(V4 a, V4 b) { return {vcgtq_f32(a.v, b.v)}; }
inline M4 operator<(V4 a, V4 b) { return {vcltq_f32(a.v, b.v)}; }
inline M4 operator<=(V4 a, V4 b) { return {vcleq_f32(a.v, b.v)}; }
inline M4 operator&(M4 a, M4 b) { return {vandq_u32(a.m, b.m)}; }
inline M4 operator|(M4 a, M4 b) { return {vorrq_u32(a.m, b.m)}; }
inline M4 vandnot(M4 a, M4 b) { return {vbicq_u32(a.m, b.m)}; }   // a and not b
inline M4 vnone() { return {vdupq_n_u32(0)}; }
inline V4 vsel(M4 m, V4 a, V4 b) { return {vbslq_f32(m.m, a.v, b.v)}; }
inline bool vany(M4 m) { return vmaxvq_u32(m.m) != 0; }
inline float vhmax(V4 a) { return vmaxvq_f32(a.v); }
// Four bytes -> a lane mask (set where the byte is non-zero).
inline M4 vmaskBytes(const uint8_t* p) {
    uint32_t x;
    std::memcpy(&x, p, 4);
    uint16x8_t w = vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(x)));
    return {vcgtq_u32(vmovl_u16(vget_low_u16(w)), vdupq_n_u32(0))};
}
#else
#include <immintrin.h>
struct V4 { __m128 v; };
struct M4 { __m128 m; };
inline V4 vload(const float* p) { return {_mm_loadu_ps(p)}; }
inline void vstore(float* p, V4 a) { _mm_storeu_ps(p, a.v); }
inline V4 vset(float x) { return {_mm_set1_ps(x)}; }
inline V4 operator+(V4 a, V4 b) { return {_mm_add_ps(a.v, b.v)}; }
inline V4 operator-(V4 a, V4 b) { return {_mm_sub_ps(a.v, b.v)}; }
inline V4 operator*(V4 a, V4 b) { return {_mm_mul_ps(a.v, b.v)}; }
inline V4 operator/(V4 a, V4 b) { return {_mm_div_ps(a.v, b.v)}; }
inline V4 vmin(V4 a, V4 b) { return {_mm_min_ps(a.v, b.v)}; }
inline V4 vmax(V4 a, V4 b) { return {_mm_max_ps(a.v, b.v)}; }
inline V4 vsqrt(V4 a) { return {_mm_sqrt_ps(a.v)}; }
inline V4 vabs(V4 a) { return {_mm_andnot_ps(_mm_set1_ps(-0.f), a.v)}; }
inline M4 operator>(V4 a, V4 b) { return {_mm_cmpgt_ps(a.v, b.v)}; }
inline M4 operator<(V4 a, V4 b) { return {_mm_cmplt_ps(a.v, b.v)}; }
inline M4 operator<=(V4 a, V4 b) { return {_mm_cmple_ps(a.v, b.v)}; }
inline M4 operator&(M4 a, M4 b) { return {_mm_and_ps(a.m, b.m)}; }
inline M4 operator|(M4 a, M4 b) { return {_mm_or_ps(a.m, b.m)}; }
inline M4 vandnot(M4 a, M4 b) { return {_mm_andnot_ps(b.m, a.m)}; }   // a and not b
inline M4 vnone() { return {_mm_setzero_ps()}; }
inline V4 vsel(M4 m, V4 a, V4 b) { return {_mm_or_ps(_mm_and_ps(m.m, a.v), _mm_andnot_ps(m.m, b.v))}; }
inline bool vany(M4 m) { return _mm_movemask_ps(m.m) != 0; }
inline float vhmax(V4 a) {
    __m128 t = _mm_max_ps(a.v, _mm_movehl_ps(a.v, a.v));
    t = _mm_max_ss(t, _mm_shuffle_ps(t, t, 1));
    return _mm_cvtss_f32(t);
}
inline M4 vmaskBytes(const uint8_t* p) {
    int32_t x;
    std::memcpy(&x, p, 4);
    __m128i z = _mm_setzero_si128();
    __m128i b = _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(x), z), z);
    return {_mm_castsi128_ps(_mm_cmpgt_epi32(b, z))};
}
#endif
