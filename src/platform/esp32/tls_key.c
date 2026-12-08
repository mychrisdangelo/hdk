#include "tls_key.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <nvs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>

static const char* TAG = "tlskey";
#define NS "cttls"
#define PEM_MAX 1024

static void* ps_alloc(size_t n) {
  void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : calloc(1, n);
}

static void wipe_free(char* p, size_t n) {
  if (!p) return;
  volatile char* v = p;
  for (size_t i = 0; i < n; i++) v[i] = 0;
  free(p);
}

void tls_key_free(tls_key_t* k) {
  wipe_free(k->key_pem, k->key_len);
  free(k->crt_pem);
  memset(k, 0, sizeof(*k));
}

// pin = base64(SHA-256(DER SubjectPublicKeyInfo)) — what curl --pinnedpubkey sha256// and connect.py compare.
static int pin_of(mbedtls_pk_context* pk, char out[45]) {
  unsigned char der[160];
  int n = mbedtls_pk_write_pubkey_der(pk, der, sizeof(der));  // written at the END of der
  if (n <= 0) return n ? n : -1;
  unsigned char h[32];
  if (mbedtls_sha256(der + sizeof(der) - n, (size_t)n, h, 0)) return -1;
  size_t ol = 0;
  if (mbedtls_base64_encode((unsigned char*)out, 45, &ol, h, sizeof(h))) return -1;
  out[ol] = 0;
  return 0;
}

static int pin_of_pem(const char* key_pem, size_t key_len, char out[45]) {
  mbedtls_pk_context pk;
  mbedtls_pk_init(&pk);
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_entropy_init(&ent);
  mbedtls_ctr_drbg_init(&drbg);
  int r = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)"tidbyt-pin", 10);
  if (!r) r = mbedtls_pk_parse_key(&pk, (const unsigned char*)key_pem, key_len, NULL, 0, mbedtls_ctr_drbg_random, &drbg);
  if (!r) r = pin_of(&pk, out);
  mbedtls_pk_free(&pk);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&ent);
  return r;
}

#define CRT_FORMAT 2  // NVS "crt_v": 2 = minimal DER serial. Missing / older = re-issue the certificate at load.

static char* nvs_blob(nvs_handle_t h, const char* k, size_t* len) {
  size_t n = 0;
  if (nvs_get_blob(h, k, NULL, &n) != ESP_OK || !n || n > PEM_MAX) return NULL;
  char* p = ps_alloc(n + 1);
  if (p && nvs_get_blob(h, k, p, &n) != ESP_OK) {
    free(p);
    return NULL;
  }
  if (p) {
    p[n] = 0;
    *len = strlen(p) + 1;  // esp-tls: PEM length including the NUL
  }
  return p;
}

static int load(tls_key_t* k, uint8_t* crt_v) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return -1;
  memset(k, 0, sizeof(*k));
  k->key_pem = nvs_blob(h, "key", &k->key_len);
  k->crt_pem = nvs_blob(h, "crt", &k->crt_len);
  if (nvs_get_u32(h, "serial", &k->serial) != ESP_OK) k->serial = 1;
  if (nvs_get_u8(h, "crt_v", crt_v) != ESP_OK) *crt_v = 1;
  nvs_close(h);
  if (!k->key_pem || !k->crt_pem || pin_of_pem(k->key_pem, k->key_len, k->pin)) {
    ESP_LOGW(TAG, "saved HTTPS key missing or unreadable");
    tls_key_free(k);
    return -1;
  }
  return 0;
}

static int save(const tls_key_t* k) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
  if (e == ESP_OK) e = nvs_set_blob(h, "key", k->key_pem, k->key_len - 1);
  if (e == ESP_OK) e = nvs_set_blob(h, "crt", k->crt_pem, k->crt_len - 1);
  if (e == ESP_OK) e = nvs_set_u32(h, "serial", k->serial);
  if (e == ESP_OK) e = nvs_set_u8(h, "crt_v", CRT_FORMAT);
  if (e == ESP_OK) e = nvs_commit(h);
  if (e != ESP_ERR_NVS_NOT_FOUND) nvs_close(h);
  if (e != ESP_OK) ESP_LOGE(TAG, "saving the HTTPS key FAILED: %s", esp_err_to_name(e));
  else ESP_LOGI(TAG, "HTTPS key #%u saved in NVS \"%s\"", (unsigned)k->serial, NS);
  return e == ESP_OK ? 0 : -1;
}

// The certificate's serial as a DER INTEGER body: no leading zero bytes (OpenSSL / Python refuse "illegal padding";
// the first firmware wrote serial 1 as 00 00 00 01), plus one 0x00 if the top bit is set (it would read negative).
static size_t der_serial(uint32_t serial, unsigned char out[5]) {
  unsigned char b[4] = {(unsigned char)(serial >> 24), (unsigned char)(serial >> 16), (unsigned char)(serial >> 8),
                        (unsigned char)serial};
  int i = 0;
  while (i < 3 && b[i] == 0) i++;
  size_t n = 0;
  if (b[i] & 0x80) out[n++] = 0;
  while (i < 4) out[n++] = b[i++];
  return n;
}

// A new P-256 key + self-signed certificate (valid 2025-2049: the Tidbyt has no clock, and nobody checks the dates:
// the computers pin the key itself).
static int make_with(tls_key_t* k, const char* cn, uint32_t serial, const char* reuse_key_pem, size_t reuse_len) {
  int64_t t0 = esp_timer_get_time();
  size_t heap0 = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  mbedtls_pk_context pk;
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509write_cert crt;
  mbedtls_pk_init(&pk);
  mbedtls_entropy_init(&ent);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_x509write_crt_init(&crt);
  memset(k, 0, sizeof(*k));
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  unsigned char pers[24];  // personalisation: this unit + now (the entropy itself is the hardware RNG, radio on)
  int64_t now = esp_timer_get_time();
  memcpy(pers, "tidbyt-key", 10);
  memcpy(pers + 10, mac, 6);
  memcpy(pers + 16, &now, 8);
  char subj[96];
  snprintf(subj, sizeof(subj), "CN=%s,O=Claude Tidbyt", cn);
  unsigned char ser[5];
  size_t ser_len = der_serial(serial, ser);
  k->key_pem = ps_alloc(PEM_MAX);
  k->crt_pem = ps_alloc(PEM_MAX);
  const char* step = "alloc";
  int r = k->key_pem && k->crt_pem ? 0 : -1;
  if (!r) step = "rng", r = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, pers, sizeof(pers));
  if (reuse_key_pem) {  // re-issue: the stored key, a fresh certificate
    if (!r) step = "parse key", r = mbedtls_pk_parse_key(&pk, (const unsigned char*)reuse_key_pem, reuse_len, NULL, 0,
                                                         mbedtls_ctr_drbg_random, &drbg);
  } else {
    if (!r) step = "pk", r = mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if (!r) step = "keygen", r = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), mbedtls_ctr_drbg_random, &drbg);
  }
  int64_t t_key = esp_timer_get_time();
  if (!r) step = "key pem", r = mbedtls_pk_write_key_pem(&pk, (unsigned char*)k->key_pem, PEM_MAX);
  if (!r) {
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
    step = "names", r = mbedtls_x509write_crt_set_subject_name(&crt, subj);
  }
  if (!r) r = mbedtls_x509write_crt_set_issuer_name(&crt, subj);
  if (!r) step = "serial", r = mbedtls_x509write_crt_set_serial_raw(&crt, ser, ser_len);
  if (!r) step = "validity", r = mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20491231235959");
  if (!r) step = "constraints", r = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
  if (!r) step = "cert pem", r = mbedtls_x509write_crt_pem(&crt, (unsigned char*)k->crt_pem, PEM_MAX, mbedtls_ctr_drbg_random, &drbg);
  if (!r) step = "pin", r = pin_of(&pk, k->pin);
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&pk);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&ent);
  if (r) {
    ESP_LOGE(TAG, "making the HTTPS key failed at %s: -0x%04x", step, (unsigned)-r);
    tls_key_free(k);
    return -1;
  }
  k->key_len = strlen(k->key_pem) + 1;
  k->crt_len = strlen(k->crt_pem) + 1;
  k->serial = serial;
  int64_t t1 = esp_timer_get_time();
  k->gen_ms = (uint32_t)((t1 - t0) / 1000);
  ESP_LOGI(TAG, "%s HTTPS key #%u (P-256, %s): keygen %lld ms, cert %lld ms, internal heap low by %d B; pin %s",
           reuse_key_pem ? "re-issued the certificate of" : "made", (unsigned)serial, cn, (t_key - t0) / 1000, (t1 - t_key) / 1000,
           (int)heap0 - (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), k->pin);
  return 0;
}

static int make(tls_key_t* k, const char* cn, uint32_t serial) { return make_with(k, cn, serial, NULL, 0); }


int tls_key_load_or_make(tls_key_t* k, const char* cn) {
  int64_t t0 = esp_timer_get_time();
  uint8_t crt_v = 0;
  if (!load(k, &crt_v)) {
    ESP_LOGI(TAG, "HTTPS key #%u loaded in %lld ms; pin %s", (unsigned)k->serial, (esp_timer_get_time() - t0) / 1000, k->pin);
    if (crt_v < CRT_FORMAT) {  // an old certificate (e.g. the padded serial): new certificate, SAME key → same pin
      ESP_LOGW(TAG, "certificate format %u < %u: re-issuing it from the same key (the pin doesn't change)",
               (unsigned)crt_v, (unsigned)CRT_FORMAT);
      tls_key_t n;
      if (make_with(&n, cn, k->serial, k->key_pem, k->key_len)) {
        ESP_LOGE(TAG, "re-issuing the certificate failed: keeping the old one");
      } else if (strcmp(n.pin, k->pin)) {
        ESP_LOGE(TAG, "re-issued certificate has a different pin (?): keeping the old one");
        tls_key_free(&n);
      } else {
        save(&n);
        tls_key_free(k);
        *k = n;
      }
    }
    return 0;
  }
  ESP_LOGI(TAG, "no HTTPS key yet: making one (first boot with this firmware)");
  if (make(k, cn, 1)) return -1;
  save(k);  // if saving fails, this boot still serves HTTPS; the next boot makes another key (computers re-pair)
  return 0;
}

int tls_key_rotate(tls_key_t* k, const char* cn) {
  tls_key_t n;
  if (make(&n, cn, k->serial + 1)) return -1;
  if (save(&n)) {
    tls_key_free(&n);
    return -1;
  }
  ESP_LOGW(TAG, "HTTPS key rotated: #%u → #%u (old pin %.12s…, new pin %s): every computer must connect again",
           (unsigned)k->serial, (unsigned)n.serial, k->pin, n.pin);
  tls_key_free(k);
  *k = n;
  return 0;
}

bool tls_only_load(void) {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "only", &v);
    nvs_close(h);
  }
  ESP_LOGI(TAG, "HTTPS ONLY: %s (saved)", v ? "on" : "off");
  return v != 0;
}

void tls_only_save(bool on) {
  nvs_handle_t h;
  esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
  if (e == ESP_OK) {
    e = nvs_set_u8(h, "only", on ? 1 : 0);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
  }
  if (e == ESP_OK) ESP_LOGI(TAG, "HTTPS ONLY %s saved (the socket split follows at the next restart)", on ? "on" : "off");
  else ESP_LOGE(TAG, "saving HTTPS ONLY FAILED: %s", esp_err_to_name(e));
}
