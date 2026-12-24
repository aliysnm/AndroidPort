#ifndef ADB_KEYS_H
#define ADB_KEYS_H

#include <windows.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>

#define KEY_BLOB 524

static int decode_key(const char *text, unsigned char *blob)
{
    DWORD size = KEY_BLOB;
    DWORD length = (DWORD) strcspn(text, " \t\r\n");
    return CryptStringToBinaryA(text, length, CRYPT_STRING_BASE64, blob, &size, NULL, NULL) && size == KEY_BLOB;
}

static int fingerprint(const unsigned char *blob, char *text, size_t size)
{
    BCRYPT_ALG_HANDLE algorithm;
    BCRYPT_HASH_HANDLE hash;
    unsigned char digest[16];
    int i, ok = 0;
    size_t used = 0;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_MD5_ALGORITHM, NULL, 0))
        return 0;
    if (!BCryptCreateHash(algorithm, &hash, NULL, 0, NULL, 0, 0)) {
        ok = !BCryptHashData(hash, (PUCHAR) blob, KEY_BLOB, 0) && !BCryptFinishHash(hash, digest, sizeof(digest), 0);
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    for (i = 0; ok && i < 16; i++)
        used += (size_t) snprintf(text + used, size - used, "%s%02X", i ? ":" : "", digest[i]);
    return ok;
}

#endif
