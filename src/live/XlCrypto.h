// (Not in the original.) The cryptography the Xbox Live client needs:
// SHA-1, HMAC-SHA1, DES and triple DES in CBC mode. Plain portable C++ (no
// kernel calls), so the client runs and is tested on a PC as well. The
// results match the Xbox kernel's XcSHA*, XcHMAC, XcDESKeyParity and
// XcBlockCryptCBC. See XlCrypto.cpp and docs/XBOX_LIVE.md.
#pragma once

#include "XlTypes.h"

// SHA-1.
struct XlSha1
{
	uint32_t state[5];
	uint64_t length;      // bytes hashed so far
	uint8_t block[64];
	size_t used;          // bytes waiting in block
};
void XlSha1Init(XlSha1 *ctx);
void XlSha1Update(XlSha1 *ctx, const void *data, size_t length);
void XlSha1Final(XlSha1 *ctx, uint8_t digest[20]);
void XlSha1Digest(const void *data, size_t length, uint8_t digest[20]);

// HMAC-SHA1 over data1 followed by data2 (either may be NULL with length
// 0), as the kernel's XcHMAC.
void XlHmacSha1(const void *key, size_t keyLength, const void *data1, size_t length1, const void *data2,
                size_t length2, uint8_t digest[20]);

// Sets each byte's low bit so the byte has odd parity (XcDESKeyParity).
void XlDesKeyParity(uint8_t *key, size_t length);

// A DES key (8 bytes) or a triple DES key (24 bytes: encrypt with the
// first, decrypt with the second, encrypt with the third).
struct XlDesKey
{
	uint64_t subkeys[3][16];
	int triple;
};
void XlDesSetKey(XlDesKey *key, const uint8_t *bytes, int triple);
// One 8-byte block in place.
void XlDesBlock(const XlDesKey *key, int encrypt, uint8_t block[8]);
// CBC over length bytes (a multiple of 8) in place; iv is updated to the
// last cipher block, as XcBlockCryptCBC's feedback.
void XlDesCbc(const XlDesKey *key, int encrypt, uint8_t *data, size_t length, uint8_t iv[8]);

// MD5.
struct XlMd5
{
	uint32_t state[4];
	uint64_t length;
	uint8_t block[64];
	size_t used;
};
void XlMd5Init(XlMd5 *ctx);
void XlMd5Update(XlMd5 *ctx, const void *data, size_t length);
void XlMd5Final(XlMd5 *ctx, uint8_t digest[16]);
void XlMd5Digest(const void *data, size_t length, uint8_t digest[16]);
// HMAC-MD5 over data1 then data2 (keys over 64 bytes are cut to 64, as
// the Xbox Live library's md5Hmac does, not hashed).
void XlHmacMd5(const void *key, size_t keyLength, const void *data1, size_t length1, const void *data2,
               size_t length2, uint8_t digest[16]);

// RC4.
struct XlRc4
{
	uint8_t s[256];
	uint8_t i, j;
};
void XlRc4Init(XlRc4 *rc4, const void *key, size_t keyLength);
void XlRc4Crypt(XlRc4 *rc4, uint8_t *data, size_t length);

// Kerberos's RC4-HMAC (encryption type 23, RFC 4757) with a 16-byte key and
// a key usage: the output is a 16-byte checksum, then the 8-byte confounder
// and the data, encrypted (length + 24 bytes).
void XlRc4HmacEncrypt(const uint8_t key[16], uint32_t usage, const uint8_t confounder[8], const void *data,
                      size_t length, uint8_t *out);
// FALSE if it's too short or the checksum is wrong; out gets length - 24
// bytes (and confounder, if not NULL, the confounder).
bool XlRc4HmacDecrypt(const uint8_t key[16], uint32_t usage, const uint8_t *in, size_t length, uint8_t *out,
                      uint8_t *confounder = NULL);
