/* Stand-in for mbedtls pkcs5.h, for the PC tests only. The real function is on the chip; here
 * the call goes to the PBKDF2-HMAC-SHA256 that libxmsg carries (checked there against the
 * RFC test vectors), so the firmware's password code runs on real hash output. */
#ifndef STUB_MBEDTLS_PKCS5_H
#define STUB_MBEDTLS_PKCS5_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { MBEDTLS_MD_NONE = 0, MBEDTLS_MD_SHA256 = 6 } mbedtls_md_type_t;
int mbedtls_pkcs5_pbkdf2_hmac_ext(mbedtls_md_type_t md_alg, const unsigned char *password,
                                  size_t plen, const unsigned char *salt, size_t slen,
                                  unsigned int iteration_count, uint32_t key_length,
                                  unsigned char *output);
#ifdef __cplusplus
}
#endif
#endif
