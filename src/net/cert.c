#include "net/cert.h"
#include "core/fsutil.h"
#include "core/log.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/oid.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CERT_FILE "cert.pem"
#define KEY_FILE "key.pem"
#define META_FILE "cert.meta"  // lista de nomes/IPs no SAN, um por linha

static void log_mbed(const char *what, int rc) {
  char buf[200];
  mbedtls_strerror(rc, buf, sizeof(buf));
  LOGE("%s falhou: -0x%04x %s", what, (unsigned) -rc, buf);
}

// Monta o texto do meta: hostname, hostname.local, localhost, 127.0.0.1, IPs.
static void build_meta(const net_info *ni, char *out, size_t cap) {
  int n = snprintf(out, cap, "%s\n%s.local\nlocalhost\n127.0.0.1\n",
                   ni->hostname, ni->hostname);
  for (int i = 0; i < ni->count && n < (int) cap; i++)
    n += snprintf(out + n, cap - (size_t) n, "%s\n", ni->addrs[i].ip);
}

// O certificado existente cobre todos os IPs atuais?
static int meta_covers(const char *meta, const net_info *ni) {
  char needle[40];
  for (int i = 0; i < ni->count; i++) {
    snprintf(needle, sizeof(needle), "\n%s\n", ni->addrs[i].ip);
    if (!strstr(meta, needle)) return 0;
  }
  return 1;
}

static int parse_ipv4(const char *s, unsigned char out[4]) {
  unsigned a, b, c, d;
  char tail;
  if (sscanf(s, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4) return 0;
  if (a > 255 || b > 255 || c > 255 || d > 255) return 0;
  out[0] = (unsigned char) a; out[1] = (unsigned char) b;
  out[2] = (unsigned char) c; out[3] = (unsigned char) d;
  return 1;
}

static void fmt_time(time_t t, char out[16]) {
  struct tm tm;
  gmtime_s(&tm, &t);
  strftime(out, 16, "%Y%m%d%H%M%S", &tm);
}

static int generate(const char *meta, tls_identity *out) {
  int rc;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_pk_context key;
  mbedtls_x509write_cert crt;
  mbedtls_x509_san_list san[24];
  unsigned char ips[24][4];
  char names[24][140];
  int nsan = 0;
  unsigned char *cert_buf = NULL, *key_buf = NULL;

  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_pk_init(&key);
  mbedtls_x509write_crt_init(&crt);

  const char *pers = "remoteplay-cert";
  if ((rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                  (const unsigned char *) pers, strlen(pers)))) {
    log_mbed("ctr_drbg_seed", rc);
    goto done;
  }

  // Chave ECDSA P-256
  if ((rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))) ||
      (rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key),
                                mbedtls_ctr_drbg_random, &drbg))) {
    log_mbed("gerar chave EC", rc);
    goto done;
  }

  // SAN: cada linha do meta vira DNS ou IP
  memset(san, 0, sizeof(san));
  const char *p = meta;
  while (*p && nsan < 24) {
    const char *e = strchr(p, '\n');
    size_t l = e ? (size_t) (e - p) : strlen(p);
    if (l > 0 && l < sizeof(names[0])) {
      memcpy(names[nsan], p, l);
      names[nsan][l] = 0;
      mbedtls_x509_san_list *s = &san[nsan];
      if (parse_ipv4(names[nsan], ips[nsan])) {
        s->node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
        s->node.san.unstructured_name.p = ips[nsan];
        s->node.san.unstructured_name.len = 4;
      } else {
        s->node.type = MBEDTLS_X509_SAN_DNS_NAME;
        s->node.san.unstructured_name.p = (unsigned char *) names[nsan];
        s->node.san.unstructured_name.len = l;
      }
      if (nsan > 0) san[nsan - 1].next = s;
      nsan++;
    }
    if (!e) break;
    p = e + 1;
  }

  char subject[200];
  snprintf(subject, sizeof(subject), "CN=remoteplay %s,O=remoteplay", names[0]);

  unsigned char serial[16];
  mbedtls_ctr_drbg_random(&drbg, serial, sizeof(serial));
  serial[0] &= 0x7f;  // positivo
  serial[0] |= 0x01;  // sem zero a esquerda

  char not_before[16], not_after[16];
  time_t now = time(NULL);
  fmt_time(now - 2 * 86400, not_before);           // tolera relogio da TV atrasado
  fmt_time(now + (time_t) 3650 * 86400, not_after);  // ~10 anos

  mbedtls_asn1_sequence eku;
  memset(&eku, 0, sizeof(eku));
  eku.buf.tag = MBEDTLS_ASN1_OID;
  eku.buf.p = (unsigned char *) MBEDTLS_OID_SERVER_AUTH;
  eku.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);

  mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&crt, &key);
  mbedtls_x509write_crt_set_issuer_key(&crt, &key);
  if ((rc = mbedtls_x509write_crt_set_subject_name(&crt, subject)) ||
      (rc = mbedtls_x509write_crt_set_issuer_name(&crt, subject)) ||
      (rc = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial))) ||
      (rc = mbedtls_x509write_crt_set_validity(&crt, not_before, not_after)) ||
      (rc = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1)) ||
      (rc = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE)) ||
      (rc = mbedtls_x509write_crt_set_ext_key_usage(&crt, &eku)) ||
      (rc = mbedtls_x509write_crt_set_subject_key_identifier(&crt)) ||
      (rc = mbedtls_x509write_crt_set_authority_key_identifier(&crt)) ||
      (rc = mbedtls_x509write_crt_set_subject_alternative_name(&crt, san))) {
    log_mbed("montar certificado", rc);
    goto done;
  }

  cert_buf = (unsigned char *) calloc(1, 8192);
  key_buf = (unsigned char *) calloc(1, 4096);
  if (!cert_buf || !key_buf) {
    rc = -1;
    goto done;
  }
  if ((rc = mbedtls_x509write_crt_pem(&crt, cert_buf, 8192, mbedtls_ctr_drbg_random, &drbg))) {
    log_mbed("x509write_crt_pem", rc);
    goto done;
  }
  if ((rc = mbedtls_pk_write_key_pem(&key, key_buf, 4096))) {
    log_mbed("pk_write_key_pem", rc);
    goto done;
  }

  out->cert_pem = (char *) cert_buf;
  out->key_pem = (char *) key_buf;
  cert_buf = key_buf = NULL;
  rc = 0;

done:
  free(cert_buf);
  free(key_buf);
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&key);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
  return rc;
}

static void compute_fingerprint(tls_identity *id) {
  mbedtls_x509_crt crt;
  mbedtls_x509_crt_init(&crt);
  id->fingerprint[0] = 0;
  if (mbedtls_x509_crt_parse(&crt, (const unsigned char *) id->cert_pem,
                             strlen(id->cert_pem) + 1) == 0) {
    unsigned char h[32];
    mbedtls_sha256(crt.raw.p, crt.raw.len, h, 0);
    for (int i = 0; i < 32; i++)
      snprintf(id->fingerprint + i * 3, 4, i < 31 ? "%02X:" : "%02X", h[i]);
  }
  mbedtls_x509_crt_free(&crt);
}

int cert_ensure(const net_info *ni, int force, tls_identity *out) {
  memset(out, 0, sizeof(*out));
  psa_crypto_init();

  const char *dir = fs_app_dir();
  char cert_path[1024], key_path[1024], meta_path[1024];
  fs_join(cert_path, sizeof(cert_path), dir, CERT_FILE);
  fs_join(key_path, sizeof(key_path), dir, KEY_FILE);
  fs_join(meta_path, sizeof(meta_path), dir, META_FILE);

  if (!force) {
    char *meta = fs_read_all(meta_path, NULL);
    char *c = fs_read_all(cert_path, NULL);
    char *k = fs_read_all(key_path, NULL);
    if (meta && c && k && meta_covers(meta, ni)) {
      free(meta);
      out->cert_pem = c;
      out->key_pem = k;
      compute_fingerprint(out);
      LOGI("Certificado carregado: %s", cert_path);
      return 0;
    }
    if (meta && c && k) LOGI("IP do PC mudou: gerando um novo certificado");
    free(meta);
    free(c);
    free(k);
  }

  char meta[2048];
  build_meta(ni, meta, sizeof(meta));
  LOGI("Gerando certificado autoassinado (ECDSA P-256)...");
  if (generate(meta, out) != 0) return -1;

  if (fs_write_all(cert_path, out->cert_pem, strlen(out->cert_pem)) ||
      fs_write_all(key_path, out->key_pem, strlen(out->key_pem)) ||
      fs_write_all(meta_path, meta, strlen(meta)))
    LOGW("Nao consegui salvar o certificado em %s (vou usar so em memoria)", dir);

  out->regenerated = 1;
  compute_fingerprint(out);
  LOGI("Certificado salvo em %s", cert_path);
  return 0;
}

void cert_free(tls_identity *id) {
  free(id->cert_pem);
  free(id->key_pem);
  id->cert_pem = id->key_pem = NULL;
}
