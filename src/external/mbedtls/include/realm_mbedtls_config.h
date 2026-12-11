/*
 * Minimal Mbed TLS configuration for realm-core: AES-256-CBC only, used to encrypt Realm files on platforms that have
 * no system AES (Android and Linux). Hashing uses the bundled SHA implementations in ../sha-1 and ../sha-2.
 *
 * Selected with -DMBEDTLS_CONFIG_FILE="realm_mbedtls_config.h". Hardware AES (ARMv8 Crypto Extensions, AES-NI) is
 * enabled automatically on the architectures that support it and chosen at run time.
 */
#ifndef REALM_MBEDTLS_CONFIG_H
#define REALM_MBEDTLS_CONFIG_H

#define MBEDTLS_HAVE_ASM
#define MBEDTLS_AES_C
#define MBEDTLS_CIPHER_MODE_CBC
#define MBEDTLS_AESNI_C
#define MBEDTLS_AESCE_C

// Smaller code and data; the table-based software fallback is only used on CPUs without AES instructions.
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_AES_FEWER_TABLES

#endif
