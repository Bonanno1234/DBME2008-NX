#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <cstdio>

struct CPU {
    uint32_t eax = 0, ecx = 0, edx = 0, ebx = 0;
    uint32_t esp = 0, ebp = 0, esi = 0, edi = 0;
    uint32_t fs_base = 0;

    bool cf = false, zf = false, sf = false, of = false, pf = false, df = false;

    double fpu_regs[8] = {0};
    int fpu_top = 0;
    uint16_t fpu_sw = 0;
    uint16_t fpu_cw = 0x037F;

    uint8_t* mem = nullptr;
    uint32_t mem_size = 0;
    uint32_t loop_ticks = 0;
    bool running = true;

    void watchdog_tick(uint32_t pc);

    static inline bool parity8(uint8_t v) {
        v ^= v >> 4; v ^= v >> 2; v ^= v >> 1;
        return (~v) & 1;
    }

    inline uint8_t r8(uint32_t a) const {
        if (__builtin_expect(a < mem_size, 1)) return mem[a];
        return 0;
    }
    inline uint16_t r16(uint32_t a) const {
        if (__builtin_expect((uint64_t)a + 2u <= mem_size, 1)) { uint16_t v; std::memcpy(&v, mem + a, 2); return v; }
        return 0;
    }
    inline uint32_t r32(uint32_t a) const {
        if (__builtin_expect((uint64_t)a + 4u <= mem_size, 1)) { uint32_t v; std::memcpy(&v, mem + a, 4); return v; }
        return 0;
    }
    inline uint64_t r64(uint32_t a) const {
        if (__builtin_expect((uint64_t)a + 8u <= mem_size, 1)) { uint64_t v; std::memcpy(&v, mem + a, 8); return v; }
        return 0;
    }
    inline float rf32(uint32_t a) const {
        if (__builtin_expect((uint64_t)a + 4u <= mem_size, 1)) { float v; std::memcpy(&v, mem + a, 4); return v; }
        return 0.0f;
    }
    inline double rf64(uint32_t a) const {
        if (__builtin_expect((uint64_t)a + 8u <= mem_size, 1)) { double v; std::memcpy(&v, mem + a, 8); return v; }
        return 0.0;
    }
    inline double rf80(uint32_t a) const {
        if ((uint64_t)a + 10u > mem_size) return 0.0;
        uint64_t mant; uint16_t se;
        std::memcpy(&mant, mem + a, 8);
        std::memcpy(&se, mem + a + 8, 2);
        int sign = (se & 0x8000) ? -1 : 1;
        int exp = (se & 0x7FFF) - 16383;
        if ((se & 0x7FFF) == 0 && mant == 0) return sign < 0 ? -0.0 : 0.0;
        return sign * std::ldexp((double)mant, exp - 63);
    }

    inline void w8(uint32_t a, uint32_t v) {
        if (__builtin_expect(a < mem_size, 1)) mem[a] = (uint8_t)v;
    }
    inline void w16(uint32_t a, uint32_t v) {
        if (__builtin_expect((uint64_t)a + 2u <= mem_size, 1)) { uint16_t t = (uint16_t)v; std::memcpy(mem + a, &t, 2); }
    }
    inline void w32(uint32_t a, uint32_t v) {
        if (__builtin_expect((uint64_t)a + 4u <= mem_size, 1)) { std::memcpy(mem + a, &v, 4); }
    }
    inline void w64(uint32_t a, uint64_t v) {
        if (__builtin_expect((uint64_t)a + 8u <= mem_size, 1)) { std::memcpy(mem + a, &v, 8); }
    }
    inline void wf32(uint32_t a, float v) {
        if (__builtin_expect((uint64_t)a + 4u <= mem_size, 1)) { std::memcpy(mem + a, &v, 4); }
    }
    inline void wf64(uint32_t a, double v) {
        if (__builtin_expect((uint64_t)a + 8u <= mem_size, 1)) { std::memcpy(mem + a, &v, 8); }
    }
    inline void wf80(uint32_t a, double v) {
        if ((uint64_t)a + 10u > mem_size) return;
        uint16_t se = 0; uint64_t mant = 0;
        if (v < 0) { se = 0x8000; v = -v; }
        if (v != 0.0) {
            int exp;
            double m = std::frexp(v, &exp);
            se |= (uint16_t)(exp - 1 + 16383);
            mant = (uint64_t)(m * (double)(1ULL << 63) * 2.0);
        }
        std::memcpy(mem + a, &mant, 8);
        std::memcpy(mem + a + 8, &se, 2);
    }

    inline void push32(uint32_t v) { esp -= 4; w32(esp, v); }
    inline uint32_t pop32() { uint32_t v = r32(esp); esp += 4; return v; }
    inline void push16(uint32_t v) { esp -= 2; w16(esp, v); }
    inline uint32_t pop16() { uint32_t v = r16(esp); esp += 2; return v; }

    inline uint32_t get_eflags() const {
        return 0x202u | (cf?1u:0u) | (pf?4u:0u) | (zf?0x40u:0u) | (sf?0x80u:0u) | (df?0x400u:0u) | (of?0x800u:0u);
    }
    inline void set_eflags(uint32_t f) {
        cf = (f & 1u) != 0; pf = (f & 4u) != 0; zf = (f & 0x40u) != 0;
        sf = (f & 0x80u) != 0; df = (f & 0x400u) != 0; of = (f & 0x800u) != 0;
    }
    inline void set_eflags_low(uint32_t f) {
        cf = (f & 1u) != 0; pf = (f & 4u) != 0; zf = (f & 0x40u) != 0; sf = (f & 0x80u) != 0;
    }

    // ALU helpers
    inline uint32_t op_add8(uint32_t a, uint32_t b) {
        a &= 0xFFu; b &= 0xFFu; uint32_t r = a + b; uint8_t r8 = (uint8_t)r;
        cf = r > 0xFFu; zf = (r8 == 0); sf = (r8 & 0x80u) != 0;
        of = (((a ^ r8) & (b ^ r8)) & 0x80u) != 0; return r8;
    }
    inline uint32_t op_add16(uint32_t a, uint32_t b) {
        a &= 0xFFFFu; b &= 0xFFFFu; uint32_t r = a + b; uint16_t r16 = (uint16_t)r;
        cf = r > 0xFFFFu; zf = (r16 == 0); sf = (r16 & 0x8000u) != 0;
        of = (((a ^ r16) & (b ^ r16)) & 0x8000u) != 0; return r16;
    }
    inline uint32_t op_add32(uint32_t a, uint32_t b) {
        uint64_t r = (uint64_t)a + (uint64_t)b; uint32_t r32 = (uint32_t)r;
        cf = r > 0xFFFFFFFFULL; zf = (r32 == 0); sf = (r32 & 0x80000000u) != 0;
        of = (((a ^ r32) & (b ^ r32)) & 0x80000000u) != 0; return r32;
    }
    inline uint32_t op_adc8(uint32_t a, uint32_t b) {
        uint32_t c = cf ? 1u : 0u; a &= 0xFFu; b &= 0xFFu; uint32_t r = a + b + c; uint8_t r8 = (uint8_t)r;
        cf = r > 0xFFu; zf = (r8 == 0); sf = (r8 & 0x80u) != 0;
        of = (((a ^ r8) & (b ^ r8)) & 0x80u) != 0; return r8;
    }
    inline uint32_t op_adc16(uint32_t a, uint32_t b) {
        uint32_t c = cf ? 1u : 0u; a &= 0xFFFFu; b &= 0xFFFFu; uint32_t r = a + b + c; uint16_t r16 = (uint16_t)r;
        cf = r > 0xFFFFu; zf = (r16 == 0); sf = (r16 & 0x8000u) != 0;
        of = (((a ^ r16) & (b ^ r16)) & 0x8000u) != 0; return r16;
    }
    inline uint32_t op_adc32(uint32_t a, uint32_t b) {
        uint64_t c = cf ? 1ULL : 0ULL; uint64_t r = (uint64_t)a + (uint64_t)b + c; uint32_t r32 = (uint32_t)r;
        cf = r > 0xFFFFFFFFULL; zf = (r32 == 0); sf = (r32 & 0x80000000u) != 0;
        of = (((a ^ r32) & (b ^ r32)) & 0x80000000u) != 0; return r32;
    }

    inline uint32_t op_sub8(uint32_t a, uint32_t b) {
        a &= 0xFFu; b &= 0xFFu; uint8_t r8 = (uint8_t)(a - b);
        cf = a < b; zf = (r8 == 0); sf = (r8 & 0x80u) != 0;
        of = (((a ^ b) & (a ^ r8)) & 0x80u) != 0; return r8;
    }
    inline uint32_t op_sub16(uint32_t a, uint32_t b) {
        a &= 0xFFFFu; b &= 0xFFFFu; uint16_t r16 = (uint16_t)(a - b);
        cf = a < b; zf = (r16 == 0); sf = (r16 & 0x8000u) != 0;
        of = (((a ^ b) & (a ^ r16)) & 0x8000u) != 0; return r16;
    }
    inline uint32_t op_sub32(uint32_t a, uint32_t b) {
        uint32_t r32 = a - b;
        cf = a < b; zf = (r32 == 0); sf = (r32 & 0x80000000u) != 0;
        of = (((a ^ b) & (a ^ r32)) & 0x80000000u) != 0; return r32;
    }
    inline uint32_t op_sbb8(uint32_t a, uint32_t b) {
        uint32_t c = cf ? 1u : 0u; a &= 0xFFu; b &= 0xFFu; uint8_t r8 = (uint8_t)(a - b - c);
        cf = a < (b + c); zf = (r8 == 0); sf = (r8 & 0x80u) != 0;
        of = (((a ^ b) & (a ^ r8)) & 0x80u) != 0; return r8;
    }
    inline uint32_t op_sbb16(uint32_t a, uint32_t b) {
        uint32_t c = cf ? 1u : 0u; a &= 0xFFFFu; b &= 0xFFFFu; uint16_t r16 = (uint16_t)(a - b - c);
        cf = a < (b + c); zf = (r16 == 0); sf = (r16 & 0x8000u) != 0;
        of = (((a ^ b) & (a ^ r16)) & 0x8000u) != 0; return r16;
    }
    inline uint32_t op_sbb32(uint32_t a, uint32_t b) {
        uint64_t c = cf ? 1ULL : 0ULL; uint32_t r32 = (uint32_t)((uint64_t)a - (uint64_t)b - c);
        cf = (uint64_t)a < ((uint64_t)b + c); zf = (r32 == 0); sf = (r32 & 0x80000000u) != 0;
        of = (((a ^ b) & (a ^ r32)) & 0x80000000u) != 0; return r32;
    }

    inline uint32_t op_logic8(uint32_t r) { r &= 0xFFu; cf = false; of = false; zf = (r == 0); sf = (r & 0x80u) != 0; return r; }
    inline uint32_t op_logic16(uint32_t r) { r &= 0xFFFFu; cf = false; of = false; zf = (r == 0); sf = (r & 0x8000u) != 0; return r; }
    inline uint32_t op_logic32(uint32_t r) { cf = false; of = false; zf = (r == 0); sf = (r & 0x80000000u) != 0; return r; }

    inline uint32_t op_inc8(uint32_t a) { uint8_t r = (uint8_t)(a + 1); zf = (r == 0); sf = (r & 0x80u) != 0; of = (r == 0x80u); return r; }
    inline uint32_t op_inc16(uint32_t a) { uint16_t r = (uint16_t)(a + 1); zf = (r == 0); sf = (r & 0x8000u) != 0; of = (r == 0x8000u); return r; }
    inline uint32_t op_inc32(uint32_t a) { uint32_t r = a + 1; zf = (r == 0); sf = (r & 0x80000000u) != 0; of = (r == 0x80000000u); return r; }

    inline uint32_t op_dec8(uint32_t a) { uint8_t r = (uint8_t)(a - 1); zf = (r == 0); sf = (r & 0x80u) != 0; of = (r == 0x7Fu); return r; }
    inline uint32_t op_dec16(uint32_t a) { uint16_t r = (uint16_t)(a - 1); zf = (r == 0); sf = (r & 0x8000u) != 0; of = (r == 0x7FFFu); return r; }
    inline uint32_t op_dec32(uint32_t a) { uint32_t r = a - 1; zf = (r == 0); sf = (r & 0x80000000u) != 0; of = (r == 0x7FFFFFFFu); return r; }

    // Shifts & rotates
    inline uint32_t op_shl8(uint32_t a, uint32_t c) { c &= 31u; a &= 0xFFu; if (!c) return a; cf = (c <= 8) ? ((a >> (8 - c)) & 1u) : false; uint8_t r = (c < 8) ? (uint8_t)(a << c) : 0; zf = !r; sf = (r & 0x80u)!=0; of = ((r >> 7) ^ (cf?1u:0u)) != 0; return r; }
    inline uint32_t op_shl16(uint32_t a, uint32_t c) { c &= 31u; a &= 0xFFFFu; if (!c) return a; cf = (c <= 16) ? ((a >> (16 - c)) & 1u) : false; uint16_t r = (c < 16) ? (uint16_t)(a << c) : 0; zf = !r; sf = (r & 0x8000u)!=0; of = ((r >> 15) ^ (cf?1u:0u)) != 0; return r; }
    inline uint32_t op_shl32(uint32_t a, uint32_t c) { c &= 31u; if (!c) return a; cf = ((a >> (32 - c)) & 1u) != 0; uint32_t r = a << c; zf = !r; sf = (r & 0x80000000u)!=0; of = ((r >> 31) ^ (cf?1u:0u)) != 0; return r; }

    inline uint32_t op_shr8(uint32_t a, uint32_t c) { c &= 31u; a &= 0xFFu; if (!c) return a; cf = (c <= 8) ? ((a >> (c - 1)) & 1u) : false; uint8_t r = (c < 8) ? (uint8_t)(a >> c) : 0; zf = !r; sf = (r & 0x80u)!=0; of = (a & 0x80u) != 0; return r; }
    inline uint32_t op_shr16(uint32_t a, uint32_t c) { c &= 31u; a &= 0xFFFFu; if (!c) return a; cf = (c <= 16) ? ((a >> (c - 1)) & 1u) : false; uint16_t r = (c < 16) ? (uint16_t)(a >> c) : 0; zf = !r; sf = (r & 0x8000u)!=0; of = (a & 0x8000u) != 0; return r; }
    inline uint32_t op_shr32(uint32_t a, uint32_t c) { c &= 31u; if (!c) return a; cf = ((a >> (c - 1)) & 1u) != 0; uint32_t r = a >> c; zf = !r; sf = (r & 0x80000000u)!=0; of = (a & 0x80000000u) != 0; return r; }

    inline uint32_t op_sar8(uint32_t a, uint32_t c) { c &= 31u; int8_t sa = (int8_t)a; if (!c) return a & 0xFFu; cf = (c < 8) ? (((uint8_t)sa >> (c - 1)) & 1u) : (sa < 0); uint8_t r = (c < 8) ? (uint8_t)(sa >> c) : (sa < 0 ? 0xFFu : 0u); zf = !r; sf = (r & 0x80u)!=0; of = false; return r; }
    inline uint32_t op_sar16(uint32_t a, uint32_t c) { c &= 31u; int16_t sa = (int16_t)a; if (!c) return a & 0xFFFFu; cf = (c < 16) ? (((uint16_t)sa >> (c - 1)) & 1u) : (sa < 0); uint16_t r = (c < 16) ? (uint16_t)(sa >> c) : (sa < 0 ? 0xFFFFu : 0u); zf = !r; sf = (r & 0x8000u)!=0; of = false; return r; }
    inline uint32_t op_sar32(uint32_t a, uint32_t c) { c &= 31u; int32_t sa = (int32_t)a; if (!c) return a; cf = ((a >> (c - 1)) & 1u) != 0; uint32_t r = (uint32_t)(sa >> c); zf = !r; sf = (r & 0x80000000u)!=0; of = false; return r; }

    inline uint32_t op_rol8(uint32_t a, uint32_t c) { c &= 7u; a &= 0xFFu; if (!c) return a; uint8_t r = (uint8_t)((a << c) | (a >> (8 - c))); cf = (r & 1u)!=0; of = ((r >> 7) ^ (r & 1u))!=0; return r; }
    inline uint32_t op_rol16(uint32_t a, uint32_t c) { c &= 15u; a &= 0xFFFFu; if (!c) return a; uint16_t r = (uint16_t)((a << c) | (a >> (16 - c))); cf = (r & 1u)!=0; of = ((r >> 15) ^ (r & 1u))!=0; return r; }
    inline uint32_t op_rol32(uint32_t a, uint32_t c) { c &= 31u; if (!c) return a; uint32_t r = (a << c) | (a >> (32 - c)); cf = (r & 1u)!=0; of = ((r >> 31) ^ (r & 1u))!=0; return r; }

    inline uint32_t op_ror8(uint32_t a, uint32_t c) { c &= 7u; a &= 0xFFu; if (!c) return a; uint8_t r = (uint8_t)((a >> c) | (a << (8 - c))); cf = (r & 0x80u)!=0; of = (((r >> 7) ^ (r >> 6)) & 1u)!=0; return r; }
    inline uint32_t op_ror16(uint32_t a, uint32_t c) { c &= 15u; a &= 0xFFFFu; if (!c) return a; uint16_t r = (uint16_t)((a >> c) | (a << (16 - c))); cf = (r & 0x8000u)!=0; of = (((r >> 15) ^ (r >> 14)) & 1u)!=0; return r; }
    inline uint32_t op_ror32(uint32_t a, uint32_t c) { c &= 31u; if (!c) return a; uint32_t r = (a >> c) | (a << (32 - c)); cf = (r & 0x80000000u)!=0; of = (((r >> 31) ^ (r >> 30)) & 1u)!=0; return r; }

    inline uint32_t op_rcl8(uint32_t a, uint32_t c) { c %= 9u; a &= 0xFFu; while (c--) { bool nc = (a & 0x80u)!=0; a = ((a << 1) | (cf?1u:0u)) & 0xFFu; cf = nc; } return a; }
    inline uint32_t op_rcl16(uint32_t a, uint32_t c) { c %= 17u; a &= 0xFFFFu; while (c--) { bool nc = (a & 0x8000u)!=0; a = ((a << 1) | (cf?1u:0u)) & 0xFFFFu; cf = nc; } return a; }
    inline uint32_t op_rcl32(uint32_t a, uint32_t c) { c &= 31u; while (c--) { bool nc = (a & 0x80000000u)!=0; a = (a << 1) | (cf?1u:0u); cf = nc; } return a; }

    inline uint32_t op_rcr8(uint32_t a, uint32_t c) { c %= 9u; a &= 0xFFu; while (c--) { bool nc = (a & 1u)!=0; a = (a >> 1) | (cf?0x80u:0u); cf = nc; } return a; }
    inline uint32_t op_rcr16(uint32_t a, uint32_t c) { c %= 17u; a &= 0xFFFFu; while (c--) { bool nc = (a & 1u)!=0; a = (a >> 1) | (cf?0x8000u:0u); cf = nc; } return a; }
    inline uint32_t op_rcr32(uint32_t a, uint32_t c) { c &= 31u; while (c--) { bool nc = (a & 1u)!=0; a = (a >> 1) | (cf?0x80000000u:0u); cf = nc; } return a; }

    inline uint32_t op_shld16(uint32_t d, uint32_t s, uint32_t c) { c &= 31u; d &= 0xFFFFu; s &= 0xFFFFu; if (!c) return d; uint32_t comb = (d << 16) | s; cf = ((comb >> (32 - c)) & 1u)!=0; uint16_t r = (uint16_t)((comb << c) >> 16); zf = !r; sf = (r & 0x8000u)!=0; return r; }
    inline uint32_t op_shld32(uint32_t d, uint32_t s, uint32_t c) { c &= 31u; if (!c) return d; cf = ((d >> (32 - c)) & 1u)!=0; uint32_t r = (d << c) | (s >> (32 - c)); zf = !r; sf = (r & 0x80000000u)!=0; return r; }
    inline uint32_t op_shrd16(uint32_t d, uint32_t s, uint32_t c) { c &= 31u; d &= 0xFFFFu; s &= 0xFFFFu; if (!c) return d; uint32_t comb = (s << 16) | d; cf = ((comb >> (c - 1)) & 1u)!=0; uint16_t r = (uint16_t)(comb >> c); zf = !r; sf = (r & 0x8000u)!=0; return r; }
    inline uint32_t op_shrd32(uint32_t d, uint32_t s, uint32_t c) { c &= 31u; if (!c) return d; cf = ((d >> (c - 1)) & 1u)!=0; uint32_t r = (d >> c) | (s << (32 - c)); zf = !r; sf = (r & 0x80000000u)!=0; return r; }

    // Mul / Div
    inline void op_mul8(uint32_t v) { uint16_t r = (uint16_t)(eax & 0xFFu) * (uint16_t)(v & 0xFFu); eax = (eax & 0xFFFF0000u) | r; cf = of = (r > 0xFFu); }
    inline void op_mul16(uint32_t v) { uint32_t r = (eax & 0xFFFFu) * (v & 0xFFFFu); eax = (eax & 0xFFFF0000u) | (r & 0xFFFFu); edx = (edx & 0xFFFF0000u) | (r >> 16); cf = of = (r > 0xFFFFu); }
    inline void op_mul32(uint32_t v) { uint64_t r = (uint64_t)eax * (uint64_t)v; eax = (uint32_t)r; edx = (uint32_t)(r >> 32); cf = of = (edx != 0); }

    inline void op_imul1_8(uint32_t v) { int16_t r = (int16_t)(int8_t)(eax & 0xFFu) * (int16_t)(int8_t)(v & 0xFFu); eax = (eax & 0xFFFF0000u) | ((uint16_t)r); cf = of = (r != (int8_t)r); }
    inline void op_imul1_16(uint32_t v) { int32_t r = (int32_t)(int16_t)(eax & 0xFFFFu) * (int32_t)(int16_t)(v & 0xFFFFu); eax = (eax & 0xFFFF0000u) | (r & 0xFFFFu); edx = (edx & 0xFFFF0000u) | (((uint32_t)r >> 16) & 0xFFFFu); cf = of = (r != (int16_t)r); }
    inline void op_imul1_32(uint32_t v) { int64_t r = (int64_t)(int32_t)eax * (int64_t)(int32_t)v; eax = (uint32_t)r; edx = (uint32_t)((uint64_t)r >> 32); cf = of = (r != (int32_t)r); }

    inline uint32_t op_imul2_16(uint32_t a, uint32_t b) { int32_t r = (int32_t)(int16_t)a * (int32_t)(int16_t)b; cf = of = (r != (int16_t)r); return (uint16_t)r; }
    inline uint32_t op_imul2_32(uint32_t a, uint32_t b) { int64_t r = (int64_t)(int32_t)a * (int64_t)(int32_t)b; cf = of = (r != (int32_t)r); return (uint32_t)r; }

    inline void op_div8(uint32_t v) { v &= 0xFFu; if (!v) return; uint16_t n = (uint16_t)(eax & 0xFFFFu); eax = (eax & 0xFFFF0000u) | ((n / v) & 0xFFu) | (((n % v) & 0xFFu) << 8); }
    inline void op_div16(uint32_t v) { v &= 0xFFFFu; if (!v) return; uint32_t n = ((edx & 0xFFFFu) << 16) | (eax & 0xFFFFu); eax = (eax & 0xFFFF0000u) | ((n / v) & 0xFFFFu); edx = (edx & 0xFFFF0000u) | ((n % v) & 0xFFFFu); }
    inline void op_div32(uint32_t v) { if (!v) return; uint64_t n = ((uint64_t)edx << 32) | eax; eax = (uint32_t)(n / v); edx = (uint32_t)(n % v); }

    inline void op_idiv8(uint32_t v) { int8_t d = (int8_t)v; if (!d) return; int16_t n = (int16_t)(eax & 0xFFFFu); eax = (eax & 0xFFFF0000u) | ((uint8_t)(n / d)) | (((uint8_t)(n % d)) << 8); }
    inline void op_idiv16(uint32_t v) { int16_t d = (int16_t)v; if (!d) return; int32_t n = (int32_t)(((edx & 0xFFFFu) << 16) | (eax & 0xFFFFu)); eax = (eax & 0xFFFF0000u) | ((uint16_t)(n / d)); edx = (edx & 0xFFFF0000u) | ((uint16_t)(n % d)); }
    inline void op_idiv32(uint32_t v) { int32_t d = (int32_t)v; if (!d) return; int64_t n = (int64_t)(((uint64_t)edx << 32) | eax); if (n == INT64_MIN && d == -1) return; eax = (uint32_t)(int32_t)(n / d); edx = (uint32_t)(int32_t)(n % d); }

    // Bit memory ops
    inline void op_bt_mem(uint32_t addr, int32_t bit) { uint32_t ba = addr + (bit >> 3); uint8_t b = r8(ba); cf = (b >> (bit & 7)) & 1u; }
    inline void op_bts_mem(uint32_t addr, int32_t bit) { uint32_t ba = addr + (bit >> 3); uint8_t b = r8(ba); cf = (b >> (bit & 7)) & 1u; w8(ba, b | (1u << (bit & 7))); }
    inline void op_btr_mem(uint32_t addr, int32_t bit) { uint32_t ba = addr + (bit >> 3); uint8_t b = r8(ba); cf = (b >> (bit & 7)) & 1u; w8(ba, b & ~(1u << (bit & 7))); }
    inline void op_btc_mem(uint32_t addr, int32_t bit) { uint32_t ba = addr + (bit >> 3); uint8_t b = r8(ba); cf = (b >> (bit & 7)) & 1u; w8(ba, b ^ (1u << (bit & 7))); }

    // String ops
    inline void step_movs(uint32_t sz) {
        int32_t d = df ? -(int32_t)sz : (int32_t)sz;
        if (sz == 1) w8(edi, r8(esi));
        else if (sz == 2) w16(edi, r16(esi));
        else w32(edi, r32(esi));
        esi += d; edi += d;
    }
    inline void rep_movs(uint32_t sz) {
        if (!ecx) return;
        uint64_t bytes = (uint64_t)ecx * sz;
        if (!df && (uint64_t)esi + bytes <= mem_size && (uint64_t)edi + bytes <= mem_size) {
            std::memmove(mem + edi, mem + esi, (size_t)bytes);
            esi += (uint32_t)bytes; edi += (uint32_t)bytes; ecx = 0; return;
        }
        while (ecx) { ecx--; step_movs(sz); }
    }
    inline void step_stos(uint32_t sz) {
        int32_t d = df ? -(int32_t)sz : (int32_t)sz;
        if (sz == 1) w8(edi, eax);
        else if (sz == 2) w16(edi, eax);
        else w32(edi, eax);
        edi += d;
    }
    inline void rep_stos(uint32_t sz) {
        if (!ecx) return;
        if (!df && sz == 1 && (uint64_t)edi + ecx <= mem_size) {
            std::memset(mem + edi, eax & 0xFF, ecx);
            edi += ecx; ecx = 0; return;
        }
        while (ecx) { ecx--; step_stos(sz); }
    }
    inline void step_lods(uint32_t sz) {
        int32_t d = df ? -(int32_t)sz : (int32_t)sz;
        if (sz == 1) eax = (eax & 0xFFFFFF00u) | r8(esi);
        else if (sz == 2) eax = (eax & 0xFFFF0000u) | r16(esi);
        else eax = r32(esi);
        esi += d;
    }
    inline void step_cmps(uint32_t sz) {
        int32_t d = df ? -(int32_t)sz : (int32_t)sz;
        if (sz == 1) op_sub8(r8(esi), r8(edi));
        else if (sz == 2) op_sub16(r16(esi), r16(edi));
        else op_sub32(r32(esi), r32(edi));
        esi += d; edi += d;
    }
    inline void rep_cmps(uint32_t sz, bool repz) {
        while (ecx) { ecx--; step_cmps(sz); if (repz ? !zf : zf) break; }
    }
    inline void step_scas(uint32_t sz) {
        int32_t d = df ? -(int32_t)sz : (int32_t)sz;
        if (sz == 1) op_sub8(eax, r8(edi));
        else if (sz == 2) op_sub16(eax, r16(edi));
        else op_sub32(eax, r32(edi));
        edi += d;
    }
    inline void rep_scas(uint32_t sz, bool repz) {
        while (ecx) { ecx--; step_scas(sz); if (repz ? !zf : zf) break; }
    }

    // x87 FPU
    inline void fpu_init() {
        fpu_top = 0; fpu_sw = 0; fpu_cw = 0x037F;
        for (int i = 0; i < 8; i++) fpu_regs[i] = 0.0;
    }
    inline double& st(int i) { return fpu_regs[(fpu_top + i) & 7]; }
    inline void fpu_push(double v) { fpu_top = (fpu_top - 1) & 7; fpu_regs[fpu_top] = v; }
    inline void fpu_pop() { fpu_top = (fpu_top + 1) & 7; }
    inline uint16_t fpu_get_sw() const { return (uint16_t)((fpu_sw & ~0x3800u) | ((fpu_top & 7) << 11)); }

    inline int64_t fpu_round(double v) const {
        if (std::isnan(v) || std::isinf(v)) return 0;
        int rc = (fpu_cw >> 10) & 3;
        if (rc == 0) return (int64_t)std::nearbyint(v);
        if (rc == 1) return (int64_t)std::floor(v);
        if (rc == 2) return (int64_t)std::ceil(v);
        return (int64_t)std::trunc(v);
    }
    inline int64_t fpu_trunc(double v) const {
        if (std::isnan(v) || std::isinf(v)) return 0;
        return (int64_t)std::trunc(v);
    }
    inline void fpu_cmp(double a, double b) {
        fpu_sw &= ~(0x4500u); // clear C3 (14), C2 (10), C0 (8)
        if (std::isnan(a) || std::isnan(b)) { fpu_sw |= 0x4500u; }
        else if (a < b)  { fpu_sw |= 0x0100u; } // C0=1
        else if (a == b) { fpu_sw |= 0x4000u; } // C3=1
    }
    inline void fpu_cmpi(double a, double b) {
        of = sf = false;
        if (std::isnan(a) || std::isnan(b)) { zf = pf = cf = true; }
        else if (a < b)  { zf = false; pf = false; cf = true; }
        else if (a == b) { zf = true;  pf = false; cf = false; }
        else             { zf = false; pf = false; cf = false; }
    }
    inline void fpu_fxam() {
        double v = st(0);
        fpu_sw &= ~0x4700u;
        if (std::signbit(v)) fpu_sw |= 0x0200u; // C1
        if (std::isnan(v)) fpu_sw |= 0x0100u;
        else if (std::isinf(v)) fpu_sw |= 0x0500u;
        else if (v == 0.0) fpu_sw |= 0x4000u;
        else fpu_sw |= 0x0400u;
    }
};
