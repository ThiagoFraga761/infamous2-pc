/* coop_auth.c - see coop_auth.h. */
#if defined(_WIN32)
#  define _CRT_RAND_S     /* rand_s: RtlGenRandom underneath */
#elif !defined(_GNU_SOURCE)
#  define _GNU_SOURCE
#endif
#include "coop_auth.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#  include <sys/random.h>
#elif defined(__APPLE__)
#  include <stdlib.h>     /* arc4random_buf */
#elif !defined(_WIN32)
#  include <fcntl.h>
#  include <unistd.h>
#endif

/* ---- SHA-256 ------------------------------------------------------------------------------ */
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha256_ctx;

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(sha256_ctx* c, const uint8_t* p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t t1 = h + S1 + ch + K[i] + w[i];
        const uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
        const uint32_t mj = (a & b) ^ (a & cc) ^ (b & cc);
        const uint32_t t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha_init(sha256_ctx* c)
{
    static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                    0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(c->h, iv, sizeof iv);
    c->len = 0;
    c->n = 0;
}

static void sha_update(sha256_ctx* c, const void* data, size_t n)
{
    const uint8_t* p = (const uint8_t*)data;
    c->len += n;
    while (n) {
        if (!c->n && n >= 64) { sha_block(c, p); p += 64; n -= 64; continue; }
        const size_t k = 64 - c->n < n ? 64 - c->n : n;
        memcpy(c->buf + c->n, p, k);
        c->n += k; p += k; n -= k;
        if (c->n == 64) { sha_block(c, c->buf); c->n = 0; }
    }
}

static void sha_final(sha256_ctx* c, uint8_t out[32])
{
    const uint64_t bits = c->len * 8u;
    const uint8_t one = 0x80, zero = 0;
    sha_update(c, &one, 1);
    while (c->n != 56) sha_update(c, &zero, 1);
    uint8_t L[8];
    for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(c, L, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(c->h[i] >> 24); out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(c->h[i] >> 8); out[4 * i + 3] = (uint8_t)c->h[i];
    }
}

void cauth_sha256(const void* p, size_t n, uint8_t out[32])
{
    sha256_ctx c;
    sha_init(&c);
    sha_update(&c, p, n);
    sha_final(&c, out);
}

/* ---- HMAC, PBKDF2 ------------------------------------------------------------------------- */
typedef struct { sha256_ctx in, out; } hmac_ctx;

static void hmac_init(hmac_ctx* h, const uint8_t* key, size_t klen)
{
    uint8_t k[64], pad[64];
    memset(k, 0, sizeof k);
    if (klen > 64) cauth_sha256(key, klen, k); else if (klen) memcpy(k, key, klen);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    sha_init(&h->in); sha_update(&h->in, pad, 64);
    for (int i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
    sha_init(&h->out); sha_update(&h->out, pad, 64);
}

static void hmac_final(hmac_ctx* h, uint8_t out[32])
{
    uint8_t inner[32];
    sha_final(&h->in, inner);
    sha_update(&h->out, inner, 32);
    sha_final(&h->out, out);
}

void cauth_hmac(const uint8_t* key, size_t klen, const void* msg, size_t mlen, uint8_t out[32])
{
    hmac_ctx h;
    hmac_init(&h, key, klen);
    sha_update(&h.in, msg, mlen);
    hmac_final(&h, out);
}

void cauth_hmac2(const uint8_t* key, size_t klen, const void* a, size_t an, const void* b, size_t bn,
                 uint8_t* out, size_t outn)
{
    hmac_ctx h;
    uint8_t full[32];
    hmac_init(&h, key, klen);
    if (an) sha_update(&h.in, a, an);
    if (bn) sha_update(&h.in, b, bn);
    hmac_final(&h, full);
    memcpy(out, full, outn < 32 ? outn : 32);
}

void cauth_pbkdf2(const void* pass, size_t plen, const void* salt, size_t slen, unsigned rounds,
                  uint8_t* out, size_t outn)
{
    hmac_ctx base;
    hmac_init(&base, (const uint8_t*)pass, plen);
    for (uint32_t blk = 1; outn; blk++) {
        uint8_t ctr[4] = { (uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk };
        uint8_t u[32], t[32];
        hmac_ctx h = base;
        sha_update(&h.in, salt, slen);
        sha_update(&h.in, ctr, 4);
        hmac_final(&h, u);
        memcpy(t, u, 32);
        for (unsigned r = 1; r < rounds; r++) {
            h = base;
            sha_update(&h.in, u, 32);
            hmac_final(&h, u);
            for (int i = 0; i < 32; i++) t[i] ^= u[i];
        }
        const size_t k = outn < 32 ? outn : 32;
        memcpy(out, t, k);
        out += k; outn -= k;
    }
}

int cauth_equal(const void* a, const void* b, size_t n)
{
    const uint8_t* x = (const uint8_t*)a;
    const uint8_t* y = (const uint8_t*)b;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(x[i] ^ y[i]);
    return d == 0;
}

int cauth_random(void* out, size_t n)
{
    uint8_t* p = (uint8_t*)out;
#if defined(_WIN32)
    while (n) {
        unsigned v;
        if (rand_s(&v) != 0) return -1;
        const size_t k = n < sizeof v ? n : sizeof v;
        memcpy(p, &v, k);
        p += k; n -= k;
    }
    return 0;
#elif defined(__linux__)
    while (n) {
        const ssize_t r = getrandom(p, n, 0);
        if (r <= 0) return -1;
        p += r; n -= (size_t)r;
    }
    return 0;
#elif defined(__APPLE__)
    arc4random_buf(p, n);
    return 0;
#else
    const int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    while (n) {
        const ssize_t r = read(fd, p, n);
        if (r <= 0) { close(fd); return -1; }
        p += r; n -= (size_t)r;
    }
    close(fd);
    return 0;
#endif
}

/* ---- the code ------------------------------------------------------------------------------ */
static const char k_alpha[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";   /* 32: no 0 O 1 I */

int cauth_new_code(char out[16])
{
    uint8_t r[CAUTH_CODE_LEN];
    if (cauth_random(r, sizeof r)) { out[0] = 0; return -1; }
    char c[CAUTH_CODE_LEN];
    for (int i = 0; i < CAUTH_CODE_LEN; i++) c[i] = k_alpha[r[i] & 31];
    snprintf(out, 16, "%.4s-%.4s", c, c + 4);
    return 0;
}

int cauth_norm_code(const char* in, char out[CAUTH_CODE_LEN + 1])
{
    int n = 0;
    out[0] = 0;
    if (!in) return -1;
    for (const char* p = in; *p; p++) {
        char ch = *p;
        if (ch == '-' || ch == ' ' || ch == '\t') continue;
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (!strchr(k_alpha, ch) || !ch) { out[0] = 0; return -1; }
        if (n == CAUTH_CODE_LEN) { out[0] = 0; return -1; }
        out[n++] = ch;
    }
    out[n] = 0;
    if (n != CAUTH_CODE_LEN) { out[0] = 0; return -1; }
    return 0;
}

static pthread_mutex_t s_cache_mu = PTHREAD_MUTEX_INITIALIZER;
static char s_cache_code[64];
static uint8_t s_cache_key[CAUTH_KEY];
static int s_cache_have;

void cauth_key_from_code(const char* code, uint8_t key[CAUTH_KEY])
{
    char norm[CAUTH_CODE_LEN + 1];
    const char* use = code ? code : "";
    if (cauth_norm_code(use, norm) == 0) use = norm;
    pthread_mutex_lock(&s_cache_mu);
    if (s_cache_have && !strcmp(s_cache_code, use)) {
        memcpy(key, s_cache_key, CAUTH_KEY);
        pthread_mutex_unlock(&s_cache_mu);
        return;
    }
    pthread_mutex_unlock(&s_cache_mu);
    static const char salt[] = "inFAMOUS2 online co-op pairing v2";
    uint8_t k[CAUTH_KEY];
    cauth_pbkdf2(use, strlen(use), salt, sizeof salt - 1, CAUTH_ROUNDS, k, sizeof k);
    pthread_mutex_lock(&s_cache_mu);
    snprintf(s_cache_code, sizeof s_cache_code, "%s", use);
    memcpy(s_cache_key, k, CAUTH_KEY);
    s_cache_have = strlen(use) < sizeof s_cache_code;
    pthread_mutex_unlock(&s_cache_mu);
    memcpy(key, k, CAUTH_KEY);
}

void cauth_subkey(const uint8_t key[CAUTH_KEY], const char* label, uint8_t out[CAUTH_KEY])
{
    cauth_hmac(key, CAUTH_KEY, label, strlen(label), out);
}
