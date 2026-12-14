/**
 * @file preferences_crypto.c
 * @brief Authenticated encrypted secret & token storage (`ChaCha20-HMAC-SHA256`
 * Encrypt-then-MAC via `c_orm_oauth2.h` with portable C89 fallback when
 * `CFC_NO_ROOM` is active) and compiler-barrier `cfc_secure_zero`.
 */

/* clang-format off */
#include <string.h>
#ifndef CFC_NO_ROOM
#include "c_orm_oauth2.h"
#endif
#include "cfc/string_safe.h"
#include "preferences_internal.h"
/* clang-format on */

CFC_NO_DISCARD cfc_error_e cfc_secure_zero(void *buf, size_t len) {
  volatile unsigned char *vp;
  size_t i;

  if (buf == NULL) {
    return (len == 0u) ? CFC_OK : CFC_ERR_INVAL;
  }
  vp = (volatile unsigned char *)buf;
  for (i = 0u; i < len; ++i) {
    vp[i] = (unsigned char)0u;
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_pref_scrub_free_str_destroy(
    const cfc_allocator_t *alloc, char **str_ptr, cfc_error_e prev_err) {
  char *s;
  void *raw;

  s = *str_ptr;
  *str_ptr = NULL;
  if (s == NULL) {
    return prev_err;
  }
  raw = (void *)s;
  return cfc_pref_free_acc_destroy(
      alloc, &raw,
      cfc_pref_err_acc_destroy(cfc_secure_zero(s, strlen(s)), prev_err));
}

#ifndef CFC_NO_ROOM

/**
 * @brief Maps a `c_orm_error_t` returned by `c_orm_oauth2_*` crypto routines to
 * `cfc_error_e`.
 * @param orm_rc Error returned by `c_orm_oauth2_*`.
 * @return `CFC_ERR_NOMEM` on memory failure, or `CFC_ERR_CRYPTO`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_map_orm_crypto_destroy(c_orm_error_t orm_rc) {
  if (orm_rc == C_ORM_ERROR_MEMORY) {
    return CFC_ERR_NOMEM;
  }
  return CFC_ERR_CRYPTO;
}

/**
 * @brief Scrubs and frees a `c-orm`-allocated heap string (`*str_ptr`), clears
 * `*str_ptr = NULL`, and preserves `prev_err`.
 * @param str_ptr Non-NULL address of heap string allocated by `c_orm_oauth2_*`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_orm_secret_str_destroy(char **str_ptr, cfc_error_e prev_err) {
  char *str;
  volatile unsigned char *vp;
  size_t i;
  size_t len;
  c_orm_error_t fr;

  str = *str_ptr;
  *str_ptr = NULL;
  if (str == NULL) {
    return prev_err;
  }
  len = strlen(str);
  vp = (volatile unsigned char *)str;
  for (i = 0u; i < len; ++i) {
    vp[i] = (unsigned char)0u;
  }
  fr = c_orm_system_free(str);
  if (fr != C_ORM_OK) {
    return cfc_pref_err_acc_destroy(cfc_pref_map_orm_crypto_destroy(fr),
                                    prev_err);
  }
  return prev_err;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_encryption_key(
    cfc_preferences_t *prefs, const unsigned char *key, size_t key_len) {
  c_orm_error_t orm_rc;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  orm_rc = c_orm_oauth2_set_encryption_key(key, key_len);
  if (orm_rc != C_ORM_OK) {
    return (cfc_error_e)((int)CFC_ERR_INVAL + ((int)orm_rc * 0));
  }
  return CFC_OK;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_secret(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const char *plaintext) {
  char *enc_hex;
  c_orm_error_t orm_rc;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || plaintext == NULL) {
    return CFC_ERR_INVAL;
  }

  enc_hex = NULL;
  orm_rc = c_orm_oauth2_encrypt_token(plaintext, &enc_hex);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_crypto_destroy(orm_rc);
  }

  rc = cfc_pref_put_str_internal(prefs, key, CFC_PREF_VAL_SECRET, enc_hex);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_pref_orm_secret_str_destroy(&enc_hex, CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  if (prefs->backend == CFC_PREFS_BACKEND_ROOM_SQLITE &&
      prefs->owns_room_db == CFC_TRUE &&
      strcmp(prefs->file_path, ":memory:") != 0) {
    return cfc_pref_apply_owner_only_perms(prefs->alloc, prefs->file_path);
  }
  return CFC_OK;

cleanup:
  return cfc_pref_orm_secret_str_destroy(&enc_hex, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_secret(
    const cfc_preferences_t *prefs, const char *key, char **out_plaintext) {
  const cfc_pref_entry_t *e;
  char *orm_plain;
  char *dup_plain;
  c_orm_error_t orm_rc;
  cfc_error_e rc;

  if (out_plaintext != NULL) {
    *out_plaintext = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_plaintext == NULL) {
    return CFC_ERR_INVAL;
  }

  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_SECRET) {
    return CFC_ERR_INVAL;
  }

  orm_plain = NULL;
  dup_plain = NULL;
  orm_rc = c_orm_oauth2_decrypt_token(e->str_val, &orm_plain);
  if (orm_rc != C_ORM_OK) {
    return cfc_pref_map_orm_crypto_destroy(orm_rc);
  }

  rc = cfc_strdup(prefs->alloc, orm_plain, &dup_plain);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_pref_orm_secret_str_destroy(&orm_plain, CFC_OK);
  if (rc != CFC_OK) {
    goto cleanup;
  }

  *out_plaintext = dup_plain;
  return CFC_OK;

cleanup:
  rc = cfc_pref_orm_secret_str_destroy(&orm_plain, rc);
  return cfc_pref_scrub_free_str_destroy(prefs->alloc, &dup_plain, rc);
}

#else /* CFC_NO_ROOM: self-contained RFC 8439 ChaCha20-HMAC-SHA256 fallback */

static unsigned char g_cfc_fallback_key[32] = {
    0x43u, 0x46u, 0x43u, 0x2du, 0x50u, 0x52u, 0x45u, 0x46u, 0x53u, 0x2du, 0x44u,
    0x45u, 0x46u, 0x41u, 0x55u, 0x4cu, 0x54u, 0x2du, 0x4bu, 0x45u, 0x59u, 0x2du,
    0x32u, 0x35u, 0x36u, 0x2du, 0x42u, 0x49u, 0x54u, 0x53u, 0x21u, 0x01u};
static uint64_t g_cfc_nonce_counter = (uint64_t)1u;

#define CFC_ROTL32(v, n) (((v) << (n)) | ((v) >> (32 - (n))))
#define CFC_ROTR32(v, n) (((v) >> (n)) | ((v) << (32 - (n))))

/**
 * @brief Decodes a 32-bit unsigned integer from 4 little-endian bytes.
 * @param p Non-NULL pointer to 4 bytes.
 * @return Decoded 32-bit unsigned integer.
 */
static uint32_t calc_le32(const unsigned char *p) {
  return ((uint32_t)p[0]) | (((uint32_t)p[1]) << 8) | (((uint32_t)p[2]) << 16) |
         (((uint32_t)p[3]) << 24);
}

/**
 * @brief Encodes a 32-bit unsigned integer into 4 little-endian bytes.
 * @param p Non-NULL output buffer of 4 bytes.
 * @param v 32-bit integer value to encode.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_write_le32_destroy(unsigned char *p,
                                                         uint32_t v) {
  p[0] = (unsigned char)(v & 0xFFu);
  p[1] = (unsigned char)((v >> 8) & 0xFFu);
  p[2] = (unsigned char)((v >> 16) & 0xFFu);
  p[3] = (unsigned char)((v >> 24) & 0xFFu);
  return CFC_OK;
}

/**
 * @brief Encodes a 32-bit unsigned integer into 4 big-endian bytes.
 * @param p Non-NULL output buffer of 4 bytes.
 * @param v 32-bit integer value to encode.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_write_be32_destroy(unsigned char *p,
                                                         uint32_t v) {
  p[0] = (unsigned char)((v >> 24) & 0xFFu);
  p[1] = (unsigned char)((v >> 16) & 0xFFu);
  p[2] = (unsigned char)((v >> 8) & 0xFFu);
  p[3] = (unsigned char)(v & 0xFFu);
  return CFC_OK;
}

/**
 * @brief Scrubs `len` bytes at `buf` via `cfc_secure_zero` while preserving
 * `prev_err`.
 * @param buf Non-NULL buffer to wipe.
 * @param len Number of bytes to wipe.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_zero_buf_destroy(void *buf, size_t len, cfc_error_e prev_err) {
  return cfc_pref_err_acc_destroy(cfc_secure_zero(buf, len), prev_err);
}

/**
 * @brief Scrubs `len` bytes at `*ptr` (if non-NULL), frees `*ptr` via `alloc`,
 * zeroes `*ptr = NULL`, and preserves `prev_err`.
 * @param alloc Optional custom allocator.
 * @param ptr Non-NULL address of heap buffer pointer.
 * @param len Byte length to zero-scrub when `*ptr != NULL`.
 * @param prev_err Previously accumulated error.
 * @return Earliest error encountered, or `CFC_OK`.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_pref_scrub_free_buf_destroy(const cfc_allocator_t *alloc, void **ptr,
                                size_t len, cfc_error_e prev_err) {
  void *raw;

  raw = *ptr;
  *ptr = NULL;
  if (raw == NULL) {
    return prev_err;
  }
  return cfc_pref_free_acc_destroy(
      alloc, &raw, cfc_pref_zero_buf_destroy(raw, len, prev_err));
}

/**
 * @brief Encrypts or decrypts `len` bytes using RFC 8439 ChaCha20 (counter 1).
 * @param key 32-byte ChaCha20 key.
 * @param nonce 12-byte ChaCha20 nonce.
 * @param in Input plaintext/ciphertext buffer.
 * @param out Output ciphertext/plaintext buffer.
 * @param len Number of bytes to process.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e cfc_chacha20_xor_destroy(
    const unsigned char key[32], const unsigned char nonce[12],
    const unsigned char *in, unsigned char *out, size_t len) {
  uint32_t st[16];
  uint32_t wk[16];
  unsigned char ks[64];
  uint32_t ctr;
  size_t off;
  size_t blk;
  size_t i;
  cfc_error_e rc;

  memset(st, 0, sizeof(st));
  memset(wk, 0, sizeof(wk));
  memset(ks, 0, sizeof(ks));
  rc = CFC_OK;
  ctr = 1u;
  off = 0u;
  while (off < len) {
    st[0] = 0x61707865u;
    st[1] = 0x3320646eu;
    st[2] = 0x79622d32u;
    st[3] = 0x6b206574u;
    for (i = 0u; i < 8u; ++i) {
      st[4u + i] = calc_le32(key + (i * 4u));
    }
    st[12] = ctr++;
    st[13] = calc_le32(nonce);
    st[14] = calc_le32(nonce + 4);
    st[15] = calc_le32(nonce + 8);
    for (i = 0u; i < 16u; ++i) {
      wk[i] = st[i];
    }
    for (i = 0u; i < 10u; ++i) {
      int r;
      static const unsigned char qr[8][4] = {
          {0, 4, 8, 12},  {1, 5, 9, 13},  {2, 6, 10, 14}, {3, 7, 11, 15},
          {0, 5, 10, 15}, {1, 6, 11, 12}, {2, 7, 8, 13},  {3, 4, 9, 14}};
      for (r = 0; r < 8; ++r) {
        uint32_t a;
        uint32_t b;
        uint32_t c;
        uint32_t d;
        a = wk[qr[r][0]];
        b = wk[qr[r][1]];
        c = wk[qr[r][2]];
        d = wk[qr[r][3]];
        a += b;
        d ^= a;
        d = CFC_ROTL32(d, 16);
        c += d;
        b ^= c;
        b = CFC_ROTL32(b, 12);
        a += b;
        d ^= a;
        d = CFC_ROTL32(d, 8);
        c += d;
        b ^= c;
        b = CFC_ROTL32(b, 7);
        wk[qr[r][0]] = a;
        wk[qr[r][1]] = b;
        wk[qr[r][2]] = c;
        wk[qr[r][3]] = d;
      }
    }
    for (i = 0u; i < 16u; ++i) {
      rc = cfc_pref_err_acc_destroy(
          cfc_write_le32_destroy(ks + (i * 4u), wk[i] + st[i]), rc);
    }
    blk = ((len - off) > 64u) ? 64u : (len - off);
    for (i = 0u; i < blk; ++i) {
      out[off + i] = (unsigned char)(in[off + i] ^ ks[i]);
    }
    off += blk;
  }
  rc = cfc_pref_zero_buf_destroy(ks, sizeof(ks), rc);
  rc = cfc_pref_zero_buf_destroy(wk, sizeof(wk), rc);
  return cfc_pref_zero_buf_destroy(st, sizeof(st), rc);
}

/**
 * @brief Compresses one 64-byte block into FIPS 180-4 SHA-256 state `h`.
 * @param h 8-word SHA-256 hash state updated in place.
 * @param blk 64-byte message block.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_sha256_block_destroy(uint32_t h[8], const unsigned char blk[64]) {
  static const uint32_t k256[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
      0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
      0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
      0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
      0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
      0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
      0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
      0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
      0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
      0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
  uint32_t w[64];
  uint32_t a, b, c, d, e, f, g, hh, t1, t2, s0, s1;
  size_t i;

  for (i = 0u; i < 16u; ++i) {
    w[i] = (((uint32_t)blk[i * 4u]) << 24) |
           (((uint32_t)blk[i * 4u + 1u]) << 16) |
           (((uint32_t)blk[i * 4u + 2u]) << 8) | ((uint32_t)blk[i * 4u + 3u]);
  }
  for (i = 16u; i < 64u; ++i) {
    s0 = CFC_ROTR32(w[i - 15u], 7) ^ CFC_ROTR32(w[i - 15u], 18) ^
         (w[i - 15u] >> 3);
    s1 = CFC_ROTR32(w[i - 2u], 17) ^ CFC_ROTR32(w[i - 2u], 19) ^
         (w[i - 2u] >> 10);
    w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
  }
  a = h[0];
  b = h[1];
  c = h[2];
  d = h[3];
  e = h[4];
  f = h[5];
  g = h[6];
  hh = h[7];
  for (i = 0u; i < 64u; ++i) {
    s1 = CFC_ROTR32(e, 6) ^ CFC_ROTR32(e, 11) ^ CFC_ROTR32(e, 25);
    t1 = hh + s1 + ((e & f) ^ ((~e) & g)) + k256[i] + w[i];
    s0 = CFC_ROTR32(a, 2) ^ CFC_ROTR32(a, 13) ^ CFC_ROTR32(a, 22);
    t2 = s0 + ((a & b) ^ (a & c) ^ (b & c));
    hh = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += hh;
  return cfc_pref_zero_buf_destroy(w, sizeof(w), CFC_OK);
}

/**
 * @brief Computes a 32-byte RFC 2104 HMAC-SHA256 tag over `msg`.
 * @param key 32-byte HMAC key.
 * @param msg Input message bytes.
 * @param msg_len Byte length of `msg`.
 * @param out_tag 32-byte destination tag buffer.
 * @return `CFC_OK` always.
 */
static CFC_NO_DISCARD cfc_error_e
cfc_hmac_sha256_destroy(const unsigned char key[32], const unsigned char *msg,
                        size_t msg_len, unsigned char out_tag[32]) {
  unsigned char pad[64];
  unsigned char blk[64];
  unsigned char inner[32];
  uint32_t h[8];
  size_t pass;
  size_t i;
  cfc_error_e rc;

  rc = CFC_OK;
  for (pass = 0u; pass < 2u; ++pass) {
    const unsigned char *src;
    size_t slen;
    uint64_t total_bits;
    size_t rem;

    src = (pass == 0u) ? msg : inner;
    slen = (pass == 0u) ? msg_len : 32u;
    for (i = 0u; i < 32u; ++i) {
      pad[i] = (unsigned char)(key[i] ^ ((pass == 0u) ? 0x36u : 0x5Cu));
    }
    for (i = 32u; i < 64u; ++i) {
      pad[i] = (unsigned char)((pass == 0u) ? 0x36u : 0x5Cu);
    }
    h[0] = 0x6a09e667u;
    h[1] = 0xbb67ae85u;
    h[2] = 0x3c6ef372u;
    h[3] = 0xa54ff53au;
    h[4] = 0x510e527fu;
    h[5] = 0x9b05688cu;
    h[6] = 0x1f83d9abu;
    h[7] = 0x5be0cd19u;
    rc = cfc_pref_err_acc_destroy(cfc_sha256_block_destroy(h, pad), rc);

    i = 0u;
    while (i + 64u <= slen) {
      rc = cfc_pref_err_acc_destroy(cfc_sha256_block_destroy(h, src + i), rc);
      i += 64u;
    }
    rem = slen - i;
    memset(blk, 0, sizeof(blk));
    if (rem > 0u) {
      memcpy(blk, src + i, rem);
    }
    blk[rem] = 0x80u;
    if (rem >= 56u) {
      rc = cfc_pref_err_acc_destroy(cfc_sha256_block_destroy(h, blk), rc);
      memset(blk, 0, sizeof(blk));
    }
    total_bits = ((uint64_t)(64u + slen)) * (uint64_t)8u;
    rc = cfc_pref_err_acc_destroy(
        cfc_write_be32_destroy(blk + 56, (uint32_t)(total_bits >> 32)), rc);
    rc = cfc_pref_err_acc_destroy(
        cfc_write_be32_destroy(blk + 60, (uint32_t)(total_bits & 0xFFFFFFFFu)),
        rc);
    rc = cfc_pref_err_acc_destroy(cfc_sha256_block_destroy(h, blk), rc);
    for (i = 0u; i < 8u; ++i) {
      rc = cfc_pref_err_acc_destroy(
          cfc_write_be32_destroy(((pass == 0u) ? inner : out_tag) + (i * 4u),
                                 h[i]),
          rc);
    }
  }
  rc = cfc_pref_zero_buf_destroy(pad, sizeof(pad), rc);
  rc = cfc_pref_zero_buf_destroy(blk, sizeof(blk), rc);
  rc = cfc_pref_zero_buf_destroy(inner, sizeof(inner), rc);
  return cfc_pref_zero_buf_destroy(h, sizeof(h), rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_encryption_key(
    cfc_preferences_t *prefs, const unsigned char *key, size_t key_len) {
  cfc_error_e rc;

  if (prefs == NULL) {
    return CFC_ERR_INVAL;
  }
  if (key == NULL && key_len == 0u) {
    rc = cfc_pref_zero_buf_destroy(g_cfc_fallback_key,
                                   sizeof(g_cfc_fallback_key), CFC_OK);
    memset(g_cfc_fallback_key, 0x5Au, sizeof(g_cfc_fallback_key));
    return rc;
  }
  if (key == NULL || key_len != 32u) {
    return CFC_ERR_INVAL;
  }
  rc = cfc_pref_zero_buf_destroy(g_cfc_fallback_key, sizeof(g_cfc_fallback_key),
                                 CFC_OK);
  memcpy(g_cfc_fallback_key, key, 32u);
  return rc;
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_set_secret(cfc_preferences_t *prefs,
                                                      const char *key,
                                                      const char *plaintext) {
  static const char hex_tbl[] = "0123456789abcdef";
  size_t pt_len;
  size_t wire_len;
  void *wire_raw;
  unsigned char *wire;
  void *hex_raw;
  char *hex_str;
  unsigned char nonce[12];
  unsigned char mac_key[32];
  size_t i;
  cfc_error_e rc;

  if (prefs == NULL || key == NULL || key[0] == '\0' || plaintext == NULL) {
    return CFC_ERR_INVAL;
  }
  pt_len = strlen(plaintext);
  wire_len = 12u + pt_len + 32u;
  wire_raw = NULL;
  hex_raw = NULL;
  memset(nonce, 0, sizeof(nonce));
  memset(mac_key, 0, sizeof(mac_key));

  rc = cfc_alloc_malloc(prefs->alloc, wire_len, &wire_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  wire = (unsigned char *)wire_raw;
  rc = cfc_write_le32_destroy(nonce,
                              (uint32_t)(g_cfc_nonce_counter & 0xFFFFFFFFu));
  rc = cfc_pref_err_acc_destroy(
      cfc_write_le32_destroy(nonce + 4, (uint32_t)(g_cfc_nonce_counter >> 32)),
      rc);
  g_cfc_nonce_counter += (uint64_t)1u;
  memcpy(wire, nonce, 12u);

  rc = cfc_pref_err_acc_destroy(
      cfc_chacha20_xor_destroy(g_cfc_fallback_key, nonce,
                               (const unsigned char *)plaintext, wire + 12u,
                               pt_len),
      rc);
  rc = cfc_pref_err_acc_destroy(
      cfc_hmac_sha256_destroy(g_cfc_fallback_key, (const unsigned char *)"mac",
                              3u, mac_key),
      rc);
  rc = cfc_pref_err_acc_destroy(
      cfc_hmac_sha256_destroy(mac_key, wire, 12u + pt_len, wire + 12u + pt_len),
      rc);
  rc = cfc_pref_zero_buf_destroy(mac_key, sizeof(mac_key), rc);

  rc = cfc_alloc_malloc(prefs->alloc, (wire_len * 2u) + 1u, &hex_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  hex_str = (char *)hex_raw;
  for (i = 0u; i < wire_len; ++i) {
    hex_str[i * 2u] = hex_tbl[(wire[i] >> 4) & 0x0Fu];
    hex_str[(i * 2u) + 1u] = hex_tbl[wire[i] & 0x0Fu];
  }
  hex_str[wire_len * 2u] = '\0';
  rc = cfc_pref_scrub_free_buf_destroy(prefs->alloc, &wire_raw, wire_len, rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  rc = cfc_pref_put_str_internal(prefs, key, CFC_PREF_VAL_SECRET, hex_str);
  if (rc != CFC_OK) {
    goto cleanup;
  }

cleanup:
  rc = cfc_pref_zero_buf_destroy(mac_key, sizeof(mac_key), rc);
  rc = cfc_pref_zero_buf_destroy(nonce, sizeof(nonce), rc);
  rc = cfc_pref_scrub_free_buf_destroy(prefs->alloc, &hex_raw, wire_len * 2u,
                                       rc);
  return cfc_pref_scrub_free_buf_destroy(prefs->alloc, &wire_raw, wire_len, rc);
}

CFC_NO_DISCARD cfc_error_e cfc_preferences_get_secret(
    const cfc_preferences_t *prefs, const char *key, char **out_plaintext) {
  const cfc_pref_entry_t *e;
  size_t hlen;
  size_t blen;
  size_t pt_len;
  void *bin_raw;
  unsigned char *bin;
  void *pt_raw;
  char *pt;
  unsigned char mac_key[32];
  unsigned char tag[32];
  unsigned char diff;
  size_t i;
  size_t k;
  cfc_error_e rc;

  if (out_plaintext != NULL) {
    *out_plaintext = NULL;
  }
  if (prefs == NULL || key == NULL || key[0] == '\0' || out_plaintext == NULL) {
    return CFC_ERR_INVAL;
  }
  e = NULL;
  rc = cfc_pref_find_entry_destroy(prefs, key, &e);
  if (e == NULL) {
    return cfc_pref_err_acc_destroy(CFC_ERR_NOT_FOUND, rc);
  }
  if (e->type != CFC_PREF_VAL_SECRET) {
    return CFC_ERR_INVAL;
  }
  hlen = strlen(e->str_val);
  if (hlen < 88u || (hlen % 2u) != 0u) {
    return CFC_ERR_CRYPTO;
  }
  blen = hlen / 2u;
  pt_len = blen - 44u;
  bin_raw = NULL;
  pt_raw = NULL;
  pt = NULL;
  memset(mac_key, 0, sizeof(mac_key));
  memset(tag, 0, sizeof(tag));

  rc = cfc_alloc_malloc(prefs->alloc, blen, &bin_raw);
  if (rc != CFC_OK) {
    return rc;
  }
  bin = (unsigned char *)bin_raw;
  for (i = 0u; i < blen; ++i) {
    unsigned char nib[2];
    for (k = 0u; k < 2u; ++k) {
      char ch;
      ch = e->str_val[(i * 2u) + k];
      if (ch >= '0' && ch <= '9') {
        nib[k] = (unsigned char)(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        nib[k] = (unsigned char)((ch - 'a') + 10);
      } else if (ch >= 'A' && ch <= 'F') {
        nib[k] = (unsigned char)((ch - 'A') + 10);
      } else {
        rc = CFC_ERR_CRYPTO;
        goto cleanup;
      }
    }
    bin[i] = (unsigned char)((nib[0] << 4) | nib[1]);
  }
  rc = cfc_hmac_sha256_destroy(g_cfc_fallback_key, (const unsigned char *)"mac",
                               3u, mac_key);
  rc = cfc_pref_err_acc_destroy(
      cfc_hmac_sha256_destroy(mac_key, bin, 12u + pt_len, tag), rc);
  rc = cfc_pref_zero_buf_destroy(mac_key, sizeof(mac_key), rc);
  diff = 0u;
  for (i = 0u; i < 32u; ++i) {
    diff |= (unsigned char)(bin[12u + pt_len + i] ^ tag[i]);
  }
  if (diff != 0u) {
    rc = cfc_pref_err_acc_destroy(CFC_ERR_CRYPTO, rc);
    goto cleanup;
  }
  rc = cfc_alloc_malloc(prefs->alloc, pt_len + 1u, &pt_raw);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  pt = (char *)pt_raw;
  if (pt_len > 0u) {
    rc = cfc_pref_err_acc_destroy(
        cfc_chacha20_xor_destroy(g_cfc_fallback_key, bin, bin + 12u,
                                 (unsigned char *)pt, pt_len),
        rc);
  }
  pt[pt_len] = '\0';
  rc = cfc_pref_scrub_free_buf_destroy(prefs->alloc, &bin_raw, blen, rc);
  if (rc != CFC_OK) {
    goto cleanup;
  }
  *out_plaintext = pt;
  pt_raw = NULL;

cleanup:
  rc = cfc_pref_zero_buf_destroy(mac_key, sizeof(mac_key), rc);
  rc = cfc_pref_zero_buf_destroy(tag, sizeof(tag), rc);
  rc = cfc_pref_scrub_free_buf_destroy(prefs->alloc, &pt_raw, pt_len, rc);
  return cfc_pref_scrub_free_buf_destroy(prefs->alloc, &bin_raw, blen, rc);
}

#endif /* !CFC_NO_ROOM */
