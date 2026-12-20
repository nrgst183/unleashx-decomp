// (Not in the original.) SHA-1, HMAC-SHA1, DES, MD5, RC4 and RC4-HMAC: see
// XlCrypto.h. Written from the standards (FIPS 180, RFC 2104, FIPS 46-3,
// RFC 1321, RFC 4757); speed doesn't matter here (keys and small packets),
// so DES works a bit at a time.
#include "XlCrypto.h"

#include <string.h>

// ---- SHA-1 ----

static uint32_t Rol(uint32_t value, int bits)
{
	return (value << bits) | (value >> (32 - bits));
}

static void Sha1Block(uint32_t state[5], const uint8_t block[64])
{
	uint32_t w[80];
	for (int i = 0; i < 16; i++)
		w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
		       ((uint32_t)block[i * 4 + 2] << 8) | block[i * 4 + 3];
	for (int i = 16; i < 80; i++)
		w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
	for (int i = 0; i < 80; i++)
	{
		uint32_t f, k;
		if (i < 20)
		{
			f = (b & c) | (~b & d);
			k = 0x5A827999;
		}
		else if (i < 40)
		{
			f = b ^ c ^ d;
			k = 0x6ED9EBA1;
		}
		else if (i < 60)
		{
			f = (b & c) | (b & d) | (c & d);
			k = 0x8F1BBCDC;
		}
		else
		{
			f = b ^ c ^ d;
			k = 0xCA62C1D6;
		}
		uint32_t t = Rol(a, 5) + f + e + k + w[i];
		e = d;
		d = c;
		c = Rol(b, 30);
		b = a;
		a = t;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
}

void XlSha1Init(XlSha1 *ctx)
{
	ctx->state[0] = 0x67452301;
	ctx->state[1] = 0xEFCDAB89;
	ctx->state[2] = 0x98BADCFE;
	ctx->state[3] = 0x10325476;
	ctx->state[4] = 0xC3D2E1F0;
	ctx->length = 0;
	ctx->used = 0;
}

void XlSha1Update(XlSha1 *ctx, const void *data, size_t length)
{
	const uint8_t *p = (const uint8_t *)data;
	ctx->length += length;
	while (length > 0)
	{
		size_t n = 64 - ctx->used;
		if (n > length)
			n = length;
		memcpy(ctx->block + ctx->used, p, n);
		ctx->used += n;
		p += n;
		length -= n;
		if (ctx->used == 64)
		{
			Sha1Block(ctx->state, ctx->block);
			ctx->used = 0;
		}
	}
}

void XlSha1Final(XlSha1 *ctx, uint8_t digest[20])
{
	uint64_t bits = ctx->length * 8;
	uint8_t pad = 0x80;
	XlSha1Update(ctx, &pad, 1);
	pad = 0;
	while (ctx->used != 56)
		XlSha1Update(ctx, &pad, 1);
	uint8_t tail[8];
	for (int i = 0; i < 8; i++)
		tail[i] = (uint8_t)(bits >> (56 - i * 8));
	XlSha1Update(ctx, tail, 8);
	for (int i = 0; i < 5; i++)
	{
		digest[i * 4] = (uint8_t)(ctx->state[i] >> 24);
		digest[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
		digest[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
		digest[i * 4 + 3] = (uint8_t)ctx->state[i];
	}
}

void XlSha1Digest(const void *data, size_t length, uint8_t digest[20])
{
	XlSha1 ctx;
	XlSha1Init(&ctx);
	XlSha1Update(&ctx, data, length);
	XlSha1Final(&ctx, digest);
}

void XlHmacSha1(const void *key, size_t keyLength, const void *data1, size_t length1, const void *data2,
                size_t length2, uint8_t digest[20])
{
	uint8_t k[64];
	memset(k, 0, sizeof(k));
	if (keyLength > 64)
		XlSha1Digest(key, keyLength, k);
	else
		memcpy(k, key, keyLength);
	uint8_t pad[64];
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x36;
	XlSha1 ctx;
	XlSha1Init(&ctx);
	XlSha1Update(&ctx, pad, 64);
	if (data1 != NULL)
		XlSha1Update(&ctx, data1, length1);
	if (data2 != NULL)
		XlSha1Update(&ctx, data2, length2);
	uint8_t inner[20];
	XlSha1Final(&ctx, inner);
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x5C;
	XlSha1Init(&ctx);
	XlSha1Update(&ctx, pad, 64);
	XlSha1Update(&ctx, inner, 20);
	XlSha1Final(&ctx, digest);
}

// ---- DES ----

void XlDesKeyParity(uint8_t *key, size_t length)
{
	for (size_t i = 0; i < length; i++)
	{
		uint8_t b = key[i] & 0xFE;
		int ones = 0;
		for (int bit = 1; bit < 8; bit++)
			ones += (b >> bit) & 1;
		key[i] = (uint8_t)(b | ((ones & 1) ? 0 : 1));
	}
}

// The tables number bits from 1, the most significant first.
static const uint8_t kIp[64] = {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4,
                                62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
                                57, 49, 41, 33, 25, 17, 9,  1, 59, 51, 43, 35, 27, 19, 11, 3,
                                61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};
static const uint8_t kFp[64] = {40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31,
                                38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
                                36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27,
                                34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9,  49, 17, 57, 25};
static const uint8_t kE[48] = {32, 1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,  8,  9,  10, 11,
                               12, 13, 12, 13, 14, 15, 16, 17, 16, 17, 18, 19, 20, 21, 20, 21,
                               22, 23, 24, 25, 24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1};
static const uint8_t kP[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1,  15, 23, 26, 5,  18, 31, 10,
                               2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6,  22, 11, 4,  25};
static const uint8_t kPc1[56] = {57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18,
                                 10, 2,  59, 51, 43, 35, 27, 19, 11, 3,  60, 52, 44, 36,
                                 63, 55, 47, 39, 31, 23, 15, 7,  62, 54, 46, 38, 30, 22,
                                 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};
static const uint8_t kPc2[48] = {14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,
                                 26, 8,  16, 7,  27, 20, 13, 2,  41, 52, 31, 37, 47, 55, 30, 40,
                                 51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};
static const uint8_t kShifts[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};
static const uint8_t kS[8][64] = {
	{14, 4,  13, 1, 2,  15, 11, 8,  3,  10, 6,  12, 5,  9,  0, 7,  0, 15, 7,  4,  14, 2,
	 13, 1,  10, 6, 12, 11, 9,  5,  3,  8,  4,  1,  14, 8,  13, 6, 2,  11, 15, 12, 9,  7,
	 3,  10, 5,  0, 15, 12, 8,  2,  4,  9,  1,  7,  5,  11, 3,  14, 10, 0,  6,  13},
	{15, 1,  8,  14, 6,  11, 3,  4,  9,  7, 2,  13, 12, 0, 5,  10, 3,  13, 4,  7, 15, 2,
	 8,  14, 12, 0,  1,  10, 6,  9,  11, 5, 0,  14, 7,  11, 10, 4, 13, 1,  5,  8, 12, 6,
	 9,  3,  2,  15, 13, 8,  10, 1,  3,  15, 4,  2,  11, 6,  7, 12, 0,  5,  14, 9},
	{10, 0,  9,  14, 6, 3,  15, 5,  1,  13, 12, 7,  11, 4,  2,  8,  13, 7,  0,  9,  3,  4,
	 6,  10, 2,  8,  5, 14, 12, 11, 15, 1,  13, 6,  4,  9,  8,  15, 3,  0,  11, 1,  2,  12,
	 5,  10, 14, 7,  1, 10, 13, 0,  6,  9,  8,  7,  4,  15, 14, 3,  11, 5,  2,  12},
	{7,  13, 14, 3, 0,  6,  9,  10, 1,  2, 8,  5,  11, 12, 4,  15, 13, 8,  11, 5,  6,  15,
	 0,  3,  4,  7, 2,  12, 1,  10, 14, 9, 10, 6,  9,  0,  12, 11, 7,  13, 15, 1,  3,  14,
	 5,  2,  8,  4, 3,  15, 0,  6,  10, 1, 13, 8,  9,  4,  5,  11, 12, 7,  2,  14},
	{2,  12, 4,  1,  7,  10, 11, 6,  8,  5,  3,  15, 13, 0, 14, 9,  14, 11, 2,  12, 4,  7,
	 13, 1,  5,  0,  15, 10, 3,  9,  8,  6,  4,  2,  1,  11, 10, 13, 7, 8,  15, 9,  12, 5,
	 6,  3,  0,  14, 11, 8,  12, 7,  1,  14, 2,  13, 6,  15, 0,  9,  10, 4,  5,  3},
	{12, 1,  10, 15, 9, 2,  6,  8,  0,  13, 3,  4,  14, 7,  5,  11, 10, 15, 4,  2,  7,  12,
	 9,  5,  6,  1,  13, 14, 0, 11, 3,  8,  9,  14, 15, 5,  2,  8,  12, 3,  7,  0,  4,  10,
	 1,  13, 11, 6,  4,  3,  2, 12, 9,  5,  15, 10, 11, 14, 1,  7,  6,  0,  8,  13},
	{4,  11, 2,  14, 15, 0, 8,  13, 3,  12, 9,  7,  5,  10, 6,  1,  13, 0,  11, 7, 4,  9,
	 1,  10, 14, 3,  5,  12, 2, 15, 8,  6,  1,  4,  11, 13, 12, 3,  7,  14, 10, 15, 6, 8,
	 0,  5,  9,  2,  6,  11, 13, 8, 1,  4,  10, 7,  9,  5,  0,  15, 14, 2,  3,  12},
	{13, 2,  8,  4,  6,  15, 11, 1,  10, 9,  3,  14, 5,  0,  12, 7,  1,  15, 13, 8,  10, 3,
	 7,  4,  12, 5,  6,  11, 0,  14, 9,  2,  7,  11, 4,  1,  9,  12, 14, 2,  0,  6,  10, 13,
	 15, 3,  5,  8,  2,  1,  14, 7,  4,  10, 8,  13, 15, 12, 9,  0,  3,  5,  6,  11},
};

// Output bit i (from the top, of outBits) is input bit table[i] (from the
// top, of inBits).
static uint64_t Permute(uint64_t in, int inBits, const uint8_t *table, int outBits)
{
	uint64_t out = 0;
	for (int i = 0; i < outBits; i++)
		out = (out << 1) | ((in >> (inBits - table[i])) & 1);
	return out;
}

static uint64_t Load64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 0; i < 8; i++)
		v = (v << 8) | p[i];
	return v;
}

static void Store64(uint64_t v, uint8_t *p)
{
	for (int i = 7; i >= 0; i--)
	{
		p[i] = (uint8_t)v;
		v >>= 8;
	}
}

static void DesSchedule(const uint8_t key[8], uint64_t subkeys[16])
{
	uint64_t cd = Permute(Load64(key), 64, kPc1, 56);
	uint32_t c = (uint32_t)(cd >> 28) & 0x0FFFFFFF;
	uint32_t d = (uint32_t)cd & 0x0FFFFFFF;
	for (int round = 0; round < 16; round++)
	{
		for (int s = 0; s < kShifts[round]; s++)
		{
			c = ((c << 1) | (c >> 27)) & 0x0FFFFFFF;
			d = ((d << 1) | (d >> 27)) & 0x0FFFFFFF;
		}
		subkeys[round] = Permute(((uint64_t)c << 28) | d, 56, kPc2, 48);
	}
}

static uint32_t Feistel(uint32_t r, uint64_t subkey)
{
	uint64_t x = Permute(r, 32, kE, 48) ^ subkey;
	uint32_t out = 0;
	for (int box = 0; box < 8; box++)
	{
		int six = (int)(x >> (42 - box * 6)) & 0x3F;
		int row = ((six >> 4) & 2) | (six & 1);
		int column = (six >> 1) & 0x0F;
		out = (out << 4) | kS[box][row * 16 + column];
	}
	return (uint32_t)Permute(out, 32, kP, 32);
}

static uint64_t DesOne(const uint64_t subkeys[16], int encrypt, uint64_t block)
{
	uint64_t x = Permute(block, 64, kIp, 64);
	uint32_t l = (uint32_t)(x >> 32);
	uint32_t r = (uint32_t)x;
	for (int round = 0; round < 16; round++)
	{
		uint32_t t = r;
		r = l ^ Feistel(r, subkeys[encrypt ? round : 15 - round]);
		l = t;
	}
	return Permute(((uint64_t)r << 32) | l, 64, kFp, 64);
}

void XlDesSetKey(XlDesKey *key, const uint8_t *bytes, int triple)
{
	key->triple = triple;
	DesSchedule(bytes, key->subkeys[0]);
	if (triple)
	{
		DesSchedule(bytes + 8, key->subkeys[1]);
		DesSchedule(bytes + 16, key->subkeys[2]);
	}
}

static uint64_t DesBlock64(const XlDesKey *key, int encrypt, uint64_t block)
{
	if (!key->triple)
		return DesOne(key->subkeys[0], encrypt, block);
	if (encrypt)
	{
		block = DesOne(key->subkeys[0], 1, block);
		block = DesOne(key->subkeys[1], 0, block);
		return DesOne(key->subkeys[2], 1, block);
	}
	block = DesOne(key->subkeys[2], 0, block);
	block = DesOne(key->subkeys[1], 1, block);
	return DesOne(key->subkeys[0], 0, block);
}

void XlDesBlock(const XlDesKey *key, int encrypt, uint8_t block[8])
{
	Store64(DesBlock64(key, encrypt, Load64(block)), block);
}

void XlDesCbc(const XlDesKey *key, int encrypt, uint8_t *data, size_t length, uint8_t iv[8])
{
	uint64_t feedback = Load64(iv);
	for (size_t at = 0; at + 8 <= length; at += 8)
	{
		uint64_t in = Load64(data + at);
		uint64_t out;
		if (encrypt)
		{
			out = DesBlock64(key, 1, in ^ feedback);
			feedback = out;
		}
		else
		{
			out = DesBlock64(key, 0, in) ^ feedback;
			feedback = in;
		}
		Store64(out, data + at);
	}
	Store64(feedback, iv);
}

// ---- MD5 ----

static const uint32_t kMd5K[64] = {
	0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
	0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
	0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
	0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
	0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
	0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
	0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
	0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
static const uint8_t kMd5R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static void Md5Block(uint32_t state[4], const uint8_t block[64])
{
	uint32_t m[16];
	for (int i = 0; i < 16; i++)
		m[i] = (uint32_t)block[i * 4] | ((uint32_t)block[i * 4 + 1] << 8) | ((uint32_t)block[i * 4 + 2] << 16) |
		       ((uint32_t)block[i * 4 + 3] << 24);
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	for (int i = 0; i < 64; i++)
	{
		uint32_t f;
		int g;
		if (i < 16)
		{
			f = (b & c) | (~b & d);
			g = i;
		}
		else if (i < 32)
		{
			f = (d & b) | (~d & c);
			g = (5 * i + 1) & 15;
		}
		else if (i < 48)
		{
			f = b ^ c ^ d;
			g = (3 * i + 5) & 15;
		}
		else
		{
			f = c ^ (b | ~d);
			g = (7 * i) & 15;
		}
		uint32_t t = d;
		d = c;
		c = b;
		b = b + Rol(a + f + kMd5K[i] + m[g], kMd5R[i]);
		a = t;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
}

void XlMd5Init(XlMd5 *ctx)
{
	ctx->state[0] = 0x67452301;
	ctx->state[1] = 0xEFCDAB89;
	ctx->state[2] = 0x98BADCFE;
	ctx->state[3] = 0x10325476;
	ctx->length = 0;
	ctx->used = 0;
}

void XlMd5Update(XlMd5 *ctx, const void *data, size_t length)
{
	const uint8_t *p = (const uint8_t *)data;
	ctx->length += length;
	while (length > 0)
	{
		size_t n = 64 - ctx->used;
		if (n > length)
			n = length;
		memcpy(ctx->block + ctx->used, p, n);
		ctx->used += n;
		p += n;
		length -= n;
		if (ctx->used == 64)
		{
			Md5Block(ctx->state, ctx->block);
			ctx->used = 0;
		}
	}
}

void XlMd5Final(XlMd5 *ctx, uint8_t digest[16])
{
	uint64_t bits = ctx->length * 8;
	uint8_t pad = 0x80;
	XlMd5Update(ctx, &pad, 1);
	pad = 0;
	while (ctx->used != 56)
		XlMd5Update(ctx, &pad, 1);
	uint8_t tail[8];
	for (int i = 0; i < 8; i++)
		tail[i] = (uint8_t)(bits >> (i * 8));
	XlMd5Update(ctx, tail, 8);
	for (int i = 0; i < 4; i++)
	{
		digest[i * 4] = (uint8_t)ctx->state[i];
		digest[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 8);
		digest[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 16);
		digest[i * 4 + 3] = (uint8_t)(ctx->state[i] >> 24);
	}
}

void XlMd5Digest(const void *data, size_t length, uint8_t digest[16])
{
	XlMd5 ctx;
	XlMd5Init(&ctx);
	XlMd5Update(&ctx, data, length);
	XlMd5Final(&ctx, digest);
}

void XlHmacMd5(const void *key, size_t keyLength, const void *data1, size_t length1, const void *data2,
               size_t length2, uint8_t digest[16])
{
	uint8_t k[64];
	memset(k, 0, sizeof(k));
	memcpy(k, key, keyLength > 64 ? 64 : keyLength);
	uint8_t pad[64];
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x36;
	XlMd5 ctx;
	XlMd5Init(&ctx);
	XlMd5Update(&ctx, pad, 64);
	if (data1 != NULL)
		XlMd5Update(&ctx, data1, length1);
	if (data2 != NULL)
		XlMd5Update(&ctx, data2, length2);
	uint8_t inner[16];
	XlMd5Final(&ctx, inner);
	for (int i = 0; i < 64; i++)
		pad[i] = k[i] ^ 0x5C;
	XlMd5Init(&ctx);
	XlMd5Update(&ctx, pad, 64);
	XlMd5Update(&ctx, inner, 16);
	XlMd5Final(&ctx, digest);
}

// ---- RC4 ----

void XlRc4Init(XlRc4 *rc4, const void *key, size_t keyLength)
{
	const uint8_t *k = (const uint8_t *)key;
	for (int i = 0; i < 256; i++)
		rc4->s[i] = (uint8_t)i;
	uint8_t j = 0;
	for (int i = 0; i < 256; i++)
	{
		j = (uint8_t)(j + rc4->s[i] + k[i % keyLength]);
		uint8_t t = rc4->s[i];
		rc4->s[i] = rc4->s[j];
		rc4->s[j] = t;
	}
	rc4->i = 0;
	rc4->j = 0;
}

void XlRc4Crypt(XlRc4 *rc4, uint8_t *data, size_t length)
{
	for (size_t n = 0; n < length; n++)
	{
		rc4->i++;
		rc4->j = (uint8_t)(rc4->j + rc4->s[rc4->i]);
		uint8_t t = rc4->s[rc4->i];
		rc4->s[rc4->i] = rc4->s[rc4->j];
		rc4->s[rc4->j] = t;
		data[n] ^= rc4->s[(uint8_t)(rc4->s[rc4->i] + rc4->s[rc4->j])];
	}
}

// ---- RC4-HMAC ----

// K1: HMAC-MD5 of the usage (4 bytes, little-endian) keyed with the key.
static void UsageKey(const uint8_t key[16], uint32_t usage, uint8_t k1[16])
{
	uint8_t t[4] = {(uint8_t)usage, (uint8_t)(usage >> 8), (uint8_t)(usage >> 16), (uint8_t)(usage >> 24)};
	XlHmacMd5(key, 16, t, 4, NULL, 0, k1);
}

void XlRc4HmacEncrypt(const uint8_t key[16], uint32_t usage, const uint8_t confounder[8], const void *data,
                      size_t length, uint8_t *out)
{
	uint8_t k1[16];
	UsageKey(key, usage, k1);
	memmove(out + 24, data, length);
	memcpy(out + 16, confounder, 8);
	XlHmacMd5(k1, 16, out + 16, length + 8, NULL, 0, out);
	uint8_t k3[16];
	XlHmacMd5(k1, 16, out, 16, NULL, 0, k3);
	XlRc4 rc4;
	XlRc4Init(&rc4, k3, 16);
	XlRc4Crypt(&rc4, out + 16, length + 8);
}

bool XlRc4HmacDecrypt(const uint8_t key[16], uint32_t usage, const uint8_t *in, size_t length, uint8_t *out,
                      uint8_t *confounderOut)
{
	if (length < 24)
		return false;
	uint8_t k1[16];
	UsageKey(key, usage, k1);
	uint8_t checksum[16];
	memcpy(checksum, in, 16);
	uint8_t confounder[8];
	memcpy(confounder, in + 16, 8);
	memmove(out, in + 24, length - 24);
	uint8_t k3[16];
	XlHmacMd5(k1, 16, checksum, 16, NULL, 0, k3);
	XlRc4 rc4;
	XlRc4Init(&rc4, k3, 16);
	XlRc4Crypt(&rc4, confounder, 8);
	XlRc4Crypt(&rc4, out, length - 24);
	uint8_t check[16];
	XlHmacMd5(k1, 16, confounder, 8, out, length - 24, check);
	if (confounderOut != NULL)
		memcpy(confounderOut, confounder, 8);
	return memcmp(check, checksum, 16) == 0;
}
