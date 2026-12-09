#include <sulfur/math/arithmetic.h>
#include <sulfur/math/hash.h>
#include "../native_internal.h"

#include <limits.h>
#include <math.h>
#include <monocypher-ed25519.h>
#include <string.h>

double sulfur_random_uniform_f64(uint64_t *state)
{
    if (state == NULL) {
        return NAN;
    }
    uint64_t value = (*state += UINT64_C(0x9e3779b97f4a7c15));
    value = (value ^ (value >> 30U)) * UINT64_C(0xbf58476d1ce4e5b9);
    value = (value ^ (value >> 27U)) * UINT64_C(0x94d049bb133111eb);
    return (double)((value ^ (value >> 31U)) >> 11U) * 0x1p-53;
}

float sulfur_math_abs_f32(float value)
{
    return fabsf(value);
}

double sulfur_math_abs_f64(double value)
{
    return fabs(value);
}

float sulfur_math_min_f32(float a, float b)
{
    return fminf(a, b);
}

double sulfur_math_min_f64(double a, double b)
{
    return fmin(a, b);
}

float sulfur_math_max_f32(float a, float b)
{
    return fmaxf(a, b);
}

double sulfur_math_max_f64(double a, double b)
{
    return fmax(a, b);
}

float sulfur_math_clamp_f32(float value, float low, float high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

double sulfur_math_clamp_f64(double value, double low, double high)
{
    if (isnan(value) || isnan(low) || isnan(high)) {
        return NAN;
    }
    if (low > high) {
        return NAN;
    }
    return value < low ? low : (value > high ? high : value);
}

float sulfur_math_lerp_f32(float a, float b, float t)
{
    return a + (b - a) * t;
}

double sulfur_math_lerp_f64(double a, double b, double t)
{
    return a + (b - a) * t;
}

void sulfur_math_hermite_weights_f64(double t, double weights[4])
{
    const double squared = t * t, cubed = squared * t;
    weights[0] = 2 * cubed - 3 * squared + 1;
    weights[1] = 3 * squared - 2 * cubed;
    weights[2] = cubed - 2 * squared + t;
    weights[3] = cubed - squared;
}

bool sulfur_math_approx_equal_f32(float a, float b, float abs_tol, float rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0f || rel_tol < 0.0f) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const float diff = fabsf(a - b);
    const float scale = fmaxf(fabsf(a), fabsf(b));
    return diff <= abs_tol + rel_tol * scale;
}

bool sulfur_math_approx_equal_f64(double a, double b, double abs_tol, double rel_tol)
{
    if (isnan(a) || isnan(b) || abs_tol < 0.0 || rel_tol < 0.0) {
        return false;
    }
    if (isinf(a) || isinf(b)) {
        return a == b;
    }
    const double diff = fabs(a - b);
    const double scale = fmax(fabs(a), fabs(b));
    return diff <= abs_tol + rel_tol * scale;
}

float sulfur_math_deg_to_rad_f32(float degrees)
{
    return degrees * (SULFUR_MATH_PI_F32 / 180.0f);
}

double sulfur_math_deg_to_rad_f64(double degrees)
{
    return degrees * (SULFUR_MATH_PI_F64 / 180.0);
}

float sulfur_math_rad_to_deg_f32(float radians)
{
    return radians * (180.0f / SULFUR_MATH_PI_F32);
}

double sulfur_math_rad_to_deg_f64(double radians)
{
    return radians * (180.0 / SULFUR_MATH_PI_F64);
}

float sulfur_math_wrap_angle_f32(float radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const float two_pi = 2.0f * SULFUR_MATH_PI_F32;
    float wrapped = fmodf(radians + SULFUR_MATH_PI_F32, two_pi);
    if (wrapped < 0.0f) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F32;
}

double sulfur_math_wrap_angle_f64(double radians)
{
    if (!isfinite(radians)) {
        return NAN;
    }
    const double two_pi = 2.0 * SULFUR_MATH_PI_F64;
    double wrapped = fmod(radians + SULFUR_MATH_PI_F64, two_pi);
    if (wrapped < 0.0) {
        wrapped += two_pi;
    }
    return wrapped - SULFUR_MATH_PI_F64;
}

int32_t sulfur_math_min_i32(int32_t a, int32_t b)
{
    return a < b ? a : b;
}

int32_t sulfur_math_max_i32(int32_t a, int32_t b)
{
    return a > b ? a : b;
}

int32_t sulfur_math_clamp_i32(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i32(int32_t value, int32_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT32_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_math_min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

uint32_t sulfur_math_max_u32(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

uint32_t sulfur_math_clamp_u32(uint32_t value, uint32_t low, uint32_t high)
{
    return value < low ? low : (value > high ? high : value);
}

int64_t sulfur_math_min_i64(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

int64_t sulfur_math_max_i64(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

int64_t sulfur_math_clamp_i64(int64_t value, int64_t low, int64_t high)
{
    return value < low ? low : (value > high ? high : value);
}

sulfur_status sulfur_math_abs_i64(int64_t value, int64_t *out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (value == INT64_MIN) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = value < 0 ? -value : value;
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_math_min_u64(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

uint64_t sulfur_math_max_u64(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

uint64_t sulfur_math_clamp_u64(uint64_t value, uint64_t low, uint64_t high)
{
    return value < low ? low : (value > high ? high : value);
}

bool sulfur_math_mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0U && b > UINT64_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

bool sulfur_math_ranges_partial_overlap(const void *a, const void *b, uint64_t bytes)
{
    return a != b && sulfur_math_ranges_overlap(a, bytes, b, bytes);
}

bool sulfur_math_ranges_overlap(const void *a, uint64_t a_bytes,
                                const void *b, uint64_t b_bytes)
{
    if (a == NULL || b == NULL || a_bytes == 0U || b_bytes == 0U) {
        return false;
    }
    const uintptr_t pa = (uintptr_t)a;
    const uintptr_t pb = (uintptr_t)b;
    if (a_bytes > UINTPTR_MAX - pa || b_bytes > UINTPTR_MAX - pb) {
        return true;
    }
    return pa < pb + b_bytes && pb < pa + a_bytes;
}

static const uint32_t SHA256_K[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
    0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
    0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
    0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
    0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
    0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
    0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
    0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
    0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

static uint32_t sha256_rotr(uint32_t x, uint32_t n)
{
    return (x >> n) | (x << (32U - n));
}

static uint32_t sha256_load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24U) |
           ((uint32_t)p[1] << 16U) |
           ((uint32_t)p[2] << 8U)  |
           ((uint32_t)p[3]);
}

static void sha256_store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24U);
    p[1] = (uint8_t)(v >> 16U);
    p[2] = (uint8_t)(v >> 8U);
    p[3] = (uint8_t)(v);
}

static void sha256_compress_block(uint32_t state[8], const uint8_t block[64])
{
    uint32_t w[64];
    for (uint32_t i = 0U; i < 16U; ++i) {
        w[i] = sha256_load_be32(block + (size_t)i * 4U);
    }
    for (uint32_t i = 16U; i < 64U; ++i) {
        const uint32_t s0 = sha256_rotr(w[i - 15U], 7U) ^
                            sha256_rotr(w[i - 15U], 18U) ^
                            (w[i - 15U] >> 3U);
        const uint32_t s1 = sha256_rotr(w[i - 2U], 17U) ^
                            sha256_rotr(w[i - 2U], 19U) ^
                            (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    for (uint32_t i = 0U; i < 64U; ++i) {
        const uint32_t s1 = sha256_rotr(e, 6U) ^ sha256_rotr(e, 11U) ^ sha256_rotr(e, 25U);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t temp1 = h + s1 + ch + SHA256_K[i] + w[i];
        const uint32_t s0 = sha256_rotr(a, 2U) ^ sha256_rotr(a, 13U) ^ sha256_rotr(a, 22U);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}


sulfur_status sulfur_sha256_init(sulfur_sha256_stream *stream)
{
    if (stream == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stream = (sulfur_sha256_stream){
        .state = {0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
                  0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U},
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sha256_update(sulfur_sha256_stream *stream, const void *data, size_t size)
{
    if (stream == NULL || (size != 0 && data == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t maximum = UINT64_MAX / 8U;
    if (stream->length > maximum || size > maximum - stream->length) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (size == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint8_t *bytes = data;
    const size_t buffered = (size_t)(stream->length % sizeof(stream->block));
    stream->length += size;
    if (buffered != 0) {
        const size_t remaining = sizeof(stream->block) - buffered;
        const size_t count = size < remaining ? size : remaining;
        memcpy(stream->block + buffered, bytes, count);
        if (count != remaining) {
            return SULFUR_STATUS_SUCCESS;
        }
        sha256_compress_block(stream->state, stream->block);
        bytes += count;
        size -= count;
    }
    while (size >= sizeof(stream->block)) {
        sha256_compress_block(stream->state, bytes);
        bytes += sizeof(stream->block);
        size -= sizeof(stream->block);
    }
    if (size != 0) {
        memcpy(stream->block, bytes, size);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sha256_finish(const sulfur_sha256_stream *stream, sulfur_sha256_digest *out)
{
    if (stream == NULL || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->length > UINT64_MAX / 8U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_sha256_stream tail = *stream;
    const size_t buffered = (size_t)(tail.length % sizeof(tail.block));
    tail.block[buffered] = 0x80U;
    memset(tail.block + buffered + 1, 0, sizeof(tail.block) - buffered - 1);
    if (buffered >= 56U) {
        sha256_compress_block(tail.state, tail.block);
        memset(tail.block, 0, sizeof(tail.block));
    }

    const uint64_t bits = tail.length * 8U;
    sha256_store_be32(tail.block + 56, (uint32_t)(bits >> 32U));
    sha256_store_be32(tail.block + 60, (uint32_t)bits);
    sha256_compress_block(tail.state, tail.block);
    for (size_t i = 0; i < 8; ++i) {
        sha256_store_be32(out->bytes + i * 4U, tail.state[i]);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sha256_single(const void *data, uint64_t length, sulfur_sha256_digest *out)
{
    if (out == NULL || (length != 0 && data == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (length > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_sha256_stream stream;
    (void)sulfur_sha256_init(&stream);
    const sulfur_status status = sulfur_sha256_update(&stream, data, (size_t)length);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_sha256_finish(&stream, out) : status;
}

sulfur_status sulfur_ed25519_verify(const uint8_t public_key[32], const uint8_t signature[64],
    const void *message, size_t size, bool *valid)
{
    if (valid == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *valid = false;
    if (public_key == NULL || signature == NULL || (size != 0 && message == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint8_t empty = 0;
    *valid = crypto_ed25519_check(signature, public_key, message != NULL ? message : &empty, size) == 0;
    return SULFUR_STATUS_SUCCESS;
}
