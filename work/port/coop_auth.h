/* coop_auth.h - the pairing code of online co-op and the keys made from it (docs/coop/
 * REMOTE_SESSION.md, "Código"). SHA-256, HMAC-SHA256 and PBKDF2-HMAC-SHA256 (FIPS 180-4,
 * RFC 2104, RFC 8018) in plain C, no library; the operating system's randomness for codes and
 * nonces. C gnu11; Linux, Windows (MinGW-w64), macOS.
 *
 * The host shows an 8-character code (40 bits, "K7QX-M2PD"); the friend types it once. Both
 * derive the same 32-byte key from it (PBKDF2, 20000 rounds: a captured packet costs an offline
 * guesser 20000 HMACs per guess), and every session packet carries a 16-byte HMAC under it. */
#ifndef COOP_AUTH_H
#define COOP_AUTH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAUTH_KEY      32
#define CAUTH_MAC      16                 /* bytes of HMAC-SHA256 a packet carries */
#define CAUTH_CODE_LEN 8                  /* characters, without the dash */
#define CAUTH_ROUNDS   20000

void cauth_sha256(const void* p, size_t n, uint8_t out[32]);
void cauth_hmac(const uint8_t* key, size_t klen, const void* msg, size_t mlen, uint8_t out[32]);
/* HMAC over two pieces (a header and a payload apart in memory), truncated to outn <= 32 */
void cauth_hmac2(const uint8_t* key, size_t klen, const void* a, size_t an, const void* b, size_t bn,
                 uint8_t* out, size_t outn);
void cauth_pbkdf2(const void* pass, size_t plen, const void* salt, size_t slen, unsigned rounds,
                  uint8_t* out, size_t outn);
/* equal in constant time */
int  cauth_equal(const void* a, const void* b, size_t n);
/* the system's randomness; 0, or -1 when there is none (then the caller must not go on) */
int  cauth_random(void* out, size_t n);

/* A fresh code: "XXXX-XXXX" from 23456789ABCDEFGHJKLMNPQRSTUVWXYZ (no 0/O/1/I). 0 or -1. */
int  cauth_new_code(char out[16]);
/* What the player typed, as the canonical 8 characters: upper case, dashes and spaces out.
 * -1 when that is not 8 characters of the set. */
int  cauth_norm_code(const char* in, char out[CAUTH_CODE_LEN + 1]);
/* The session key for a code (normalised first; anything else is used as typed, so the tests
 * can pass ""). Cached: the same code twice costs one PBKDF2. */
void cauth_key_from_code(const char* code, uint8_t key[CAUTH_KEY]);
/* A key for another use of the same secret (label: "video", ...). */
void cauth_subkey(const uint8_t key[CAUTH_KEY], const char* label, uint8_t out[CAUTH_KEY]);

#ifdef __cplusplus
}
#endif
#endif
