// (Not in the original.) The security gateway's key exchange and XSP: see
// XlSecure.h.
//
// As the retail library does it:
//   - the request (CXnIp::IpXmitKeyExXbToSg): SPI 0, then the header
//     (0x5802, 24 bytes: 0, 1 if it's the logon's gateway, the Xbox's SPI,
//     its nonce, a key id), the Diffie-Hellman value (0x5880, 100 bytes),
//     the AP-REQ (0x5882; AP options 0x20000000, its checksum of type -131
//     the HMAC-SHA1 of the header and the value keyed with the session key,
//     sequence number 0, usage 11) and random padding (0x5886) to 1332
//     bytes after the SPI;
//   - the answer (CXnIp::IpRecvKeyExSgToXb): the header (0x5803, 64 bytes:
//     flags 1 for DES or 2 for triple DES, the Xbox's SPI and nonce back,
//     the gateway's SPI (low byte 0) and nonce, then 32 bytes in triple DES
//     with the receiving key, IV the gateway's nonce, whose last WORD must
//     be 0), the gateway's value (0x5880), the settings for the logon's
//     gateway (0x5887, 0x11C to 0x91C bytes, encrypted the same way) and
//     last the AP-REP (0x5883; usage 12): the time of an authenticator sent
//     and, as its subkey (type -131), the HMAC-SHA1 of everything before
//     the AP-REP keyed with the session key;
//   - the keys (CXnIp::SecRegSetKey): the shared secret (96 bytes,
//     little-endian) and the two nonces (the Xbox's first) through five
//     HMAC-SHA1 rounds keyed with the session key, the secret's first byte
//     counting up: rounds 0-1 the sending HMAC key (16 bytes) and DES key
//     (24), rounds 2-3 the receiving ones, round 4 the sending and
//     receiving IV seeds (8 bytes each); the DES keys get odd parity;
//   - XSP (CXnIp::IpXmitXsp, IpRecvXsp): the SPI with flags in its low byte
//     (kind in bits 0-4, the count of zero bytes padding the body in bits
//     5-7), the body in CBC with the IV made from the sequence number
//     (IpCalcIvAtSeq), then the sequence number's low WORD and the first 10
//     bytes of the HMAC-SHA1 of {that WORD, the high WORD, the SPI with its
//     flags} and the body.
#include "XlSecure.h"

#include <string.h>

#include "XlCrypto.h"

// ---- Big numbers (Montgomery multiplication, 32-bit words) ----

static uint32_t InverseNegated(uint32_t m0)
{
	// -m0^-1 mod 2^32 (m0 odd), by Newton's method.
	uint32_t x = m0;
	for (int i = 0; i < 5; i++)
		x *= 2 - m0 * x;
	return (uint32_t)(0 - x);
}

static bool AtLeast(const uint32_t *a, const uint32_t *b, int words)
{
	for (int i = words - 1; i >= 0; i--)
	{
		if (a[i] != b[i])
			return a[i] > b[i];
	}
	return true;
}

static void Subtract(uint32_t *a, const uint32_t *b, int words)
{
	uint64_t borrow = 0;
	for (int i = 0; i < words; i++)
	{
		uint64_t d = (uint64_t)a[i] - b[i] - borrow;
		a[i] = (uint32_t)d;
		borrow = (d >> 63) & 1;
	}
}

#define XL_MAX_WORDS 64

// r = a * b / 2^(32 words) mod m.
static void MontMul(uint32_t *r, const uint32_t *a, const uint32_t *b, const uint32_t *m, uint32_t inv, int n)
{
	uint32_t t[XL_MAX_WORDS + 2];
	memset(t, 0, sizeof(uint32_t) * (n + 2));
	for (int i = 0; i < n; i++)
	{
		uint64_t carry = 0;
		for (int j = 0; j < n; j++)
		{
			uint64_t s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + carry;
			t[j] = (uint32_t)s;
			carry = s >> 32;
		}
		uint64_t s = (uint64_t)t[n] + carry;
		t[n] = (uint32_t)s;
		t[n + 1] = (uint32_t)(s >> 32);
		uint32_t q = t[0] * inv;
		s = (uint64_t)t[0] + (uint64_t)q * m[0];
		carry = s >> 32;
		for (int j = 1; j < n; j++)
		{
			s = (uint64_t)t[j] + (uint64_t)q * m[j] + carry;
			t[j - 1] = (uint32_t)s;
			carry = s >> 32;
		}
		s = (uint64_t)t[n] + carry;
		t[n - 1] = (uint32_t)s;
		t[n] = t[n + 1] + (uint32_t)(s >> 32);
	}
	if (t[n] != 0 || AtLeast(t, m, n))
		Subtract(t, m, n);
	memcpy(r, t, sizeof(uint32_t) * n);
}

void XlModExp(uint32_t *result, const uint32_t *a, const uint32_t *e, const uint32_t *m, int words)
{
	uint32_t inv = InverseNegated(m[0]);
	// R^2 mod m, by doubling 1 (2 * 32 * words) times.
	uint32_t r2[XL_MAX_WORDS];
	memset(r2, 0, sizeof(r2));
	r2[0] = 1;
	for (int i = 0; i < 64 * words; i++)
	{
		uint32_t top = r2[words - 1] >> 31;
		for (int j = words - 1; j > 0; j--)
			r2[j] = (r2[j] << 1) | (r2[j - 1] >> 31);
		r2[0] <<= 1;
		if (top || AtLeast(r2, m, words))
			Subtract(r2, m, words);
	}
	uint32_t base[XL_MAX_WORDS], x[XL_MAX_WORDS], one[XL_MAX_WORDS];
	memcpy(base, a, sizeof(uint32_t) * words);
	while (AtLeast(base, m, words))
		Subtract(base, m, words);
	MontMul(base, base, r2, m, inv, words);
	memset(one, 0, sizeof(one));
	one[0] = 1;
	MontMul(x, one, r2, m, inv, words);   // 1 in Montgomery form
	for (int i = words * 32 - 1; i >= 0; i--)
	{
		MontMul(x, x, x, m, inv, words);
		if ((e[i / 32] >> (i % 32)) & 1)
			MontMul(x, x, base, m, inv, words);
	}
	MontMul(result, x, one, m, inv, words);
}

// ---- Diffie-Hellman, Oakley group 1 ----

// The prime (RFC 2409, 768 bits), big-endian.
static const uint8_t kOakley1Prime[XL_DH_SIZE] = {
	0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xC9, 0x0F, 0xDA, 0xA2, 0x21, 0x68, 0xC2, 0x34,
	0xC4, 0xC6, 0x62, 0x8B, 0x80, 0xDC, 0x1C, 0xD1, 0x29, 0x02, 0x4E, 0x08, 0x8A, 0x67, 0xCC, 0x74,
	0x02, 0x0B, 0xBE, 0xA6, 0x3B, 0x13, 0x9B, 0x22, 0x51, 0x4A, 0x08, 0x79, 0x8E, 0x34, 0x04, 0xDD,
	0xEF, 0x95, 0x19, 0xB3, 0xCD, 0x3A, 0x43, 0x1B, 0x30, 0x2B, 0x0A, 0x6D, 0xF2, 0x5F, 0x14, 0x37,
	0x4F, 0xE1, 0x35, 0x6D, 0x6D, 0x51, 0xC2, 0x45, 0xE4, 0x85, 0xB5, 0x76, 0x62, 0x5E, 0x7E, 0xC6,
	0xF4, 0x4C, 0x42, 0xE9, 0xA6, 0x3A, 0x36, 0x20, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

#define XL_DH_WORDS (XL_DH_SIZE / 4)

static void PrimeWords(uint32_t *p)
{
	for (int i = 0; i < XL_DH_WORDS; i++)
	{
		const uint8_t *b = kOakley1Prime + XL_DH_SIZE - 4 - i * 4;
		p[i] = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
	}
}

static void BytesToWords(const uint8_t *bytes, uint32_t *words, int count)
{
	for (int i = 0; i < count; i++)
		words[i] = (uint32_t)bytes[i * 4] | ((uint32_t)bytes[i * 4 + 1] << 8) | ((uint32_t)bytes[i * 4 + 2] << 16) |
		           ((uint32_t)bytes[i * 4 + 3] << 24);
}

static void WordsToBytes(const uint32_t *words, uint8_t *bytes, int count)
{
	for (int i = 0; i < count; i++)
	{
		bytes[i * 4] = (uint8_t)words[i];
		bytes[i * 4 + 1] = (uint8_t)(words[i] >> 8);
		bytes[i * 4 + 2] = (uint8_t)(words[i] >> 16);
		bytes[i * 4 + 3] = (uint8_t)(words[i] >> 24);
	}
}

void XlDhShared(const uint8_t secret[XL_DH_SIZE], const uint8_t peerValue[XL_DH_SIZE], uint8_t shared[XL_DH_SIZE])
{
	uint32_t p[XL_DH_WORDS], a[XL_DH_WORDS], e[XL_DH_WORDS], r[XL_DH_WORDS];
	PrimeWords(p);
	BytesToWords(peerValue, a, XL_DH_WORDS);
	BytesToWords(secret, e, XL_DH_WORDS);
	XlModExp(r, a, e, p, XL_DH_WORDS);
	WordsToBytes(r, shared, XL_DH_WORDS);
}

void XlDhPublic(const uint8_t secret[XL_DH_SIZE], uint8_t value[XL_DH_SIZE])
{
	uint8_t two[XL_DH_SIZE];
	memset(two, 0, sizeof(two));
	two[0] = 2;
	XlDhShared(secret, two, value);
}

bool XlDhValueInvalid(const uint8_t value[XL_DH_SIZE])
{
	uint32_t v[XL_DH_WORDS], p[XL_DH_WORDS];
	BytesToWords(value, v, XL_DH_WORDS);
	PrimeWords(p);
	bool small = v[0] <= 1;
	for (int i = 1; i < XL_DH_WORDS && small; i++)
		small = v[i] == 0;
	if (small)
		return true;
	p[0] -= 1;   // (p is odd: p - 1 without a borrow)
	return AtLeast(v, p, XL_DH_WORDS);
}

// ---- Keys ----

static void SetKeys(XlXspKeys *keys, const uint8_t *first, const uint8_t *second, const uint8_t *iv)
{
	uint8_t both[40];
	memcpy(both, first, 20);
	memcpy(both + 20, second, 20);
	memcpy(keys->hmacKey, both, 16);
	memcpy(keys->desKey, both + 16, 24);
	XlDesKeyParity(keys->desKey, 24);
	memcpy(keys->ivSeed, iv, 8);
	keys->triple = 1;
}

void XlDeriveXspKeys(const uint8_t sessionKey[16], const uint8_t shared[XL_DH_SIZE], const uint8_t xboxNonce[8],
                     const uint8_t gatewayNonce[8], XlXspKeys *send, XlXspKeys *receive)
{
	uint8_t input[XL_DH_SIZE + 16];
	memcpy(input, shared, XL_DH_SIZE);
	memcpy(input + XL_DH_SIZE, xboxNonce, 8);
	memcpy(input + XL_DH_SIZE + 8, gatewayNonce, 8);
	uint8_t rounds[5][20];
	for (int i = 0; i < 5; i++)
	{
		XlHmacSha1(sessionKey, 16, input, sizeof(input), NULL, 0, rounds[i]);
		input[0]++;
	}
	SetKeys(send, rounds[0], rounds[1], rounds[4]);
	SetKeys(receive, rounds[2], rounds[3], rounds[4] + 8);
}

void XlXspIv(const uint8_t seed[8], uint32_t sequence, uint8_t iv[8])
{
	uint32_t low = (uint32_t)seed[0] | ((uint32_t)seed[1] << 8) | ((uint32_t)seed[2] << 16) | ((uint32_t)seed[3] << 24);
	uint32_t high = (uint32_t)seed[4] | ((uint32_t)seed[5] << 8) | ((uint32_t)seed[6] << 16) | ((uint32_t)seed[7] << 24);
	uint64_t a = (uint64_t)low * sequence;
	uint64_t b = (uint64_t)high * sequence;
	uint32_t words[2] = {(uint32_t)a ^ (uint32_t)(b >> 32), (uint32_t)(a >> 32) ^ (uint32_t)b};
	WordsToBytes(words, iv, 2);
}

// ---- The key exchange ----

static void Put16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void Put32(uint8_t *p, uint32_t v)
{
	Put16(p, v);
	Put16(p + 2, v >> 16);
}

static uint32_t Get16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t Get32(const uint8_t *p)
{
	return Get16(p) | (Get16(p + 2) << 16);
}

static void AppendElement(XlBytes &out, uint16_t tag, const uint8_t *data, size_t length)
{
	uint8_t head[4];
	Put16(head, tag);
	Put16(head + 2, (uint32_t)(length + 4));
	out.insert(out.end(), head, head + 4);
	if (length > 0)
		out.insert(out.end(), data, data + length);
}

XlBytes XlBuildKeyExRequest(const XlKeyExRequest &request)
{
	XlBytes out(4, 0);   // SPI 0
	uint8_t header[24];
	Put16(header, 0x5802);
	Put16(header + 2, 24);
	Put16(header + 4, 0);
	Put16(header + 6, request.primary ? 1 : 0);
	Put32(header + 8, request.spi);
	memcpy(header + 12, request.nonce, 8);
	Put32(header + 20, request.keyId);
	out.insert(out.end(), header, header + 24);
	AppendElement(out, 0x5880, request.dhValue, XL_DH_SIZE);

	XlApRequest ap = request.ap;
	ap.checksumType = -131;
	ap.checksum.resize(20);
	XlHmacSha1(ap.sessionKey, 16, &out[4], out.size() - 4, NULL, 0, &ap.checksum[0]);
	ap.options = 0x20000000;
	ap.sequence = 0;
	ap.usage = 11;
	XlBytes apReq = XlBuildApRequest(ap);
	AppendElement(out, 0x5882, &apReq[0], apReq.size());

	// Padding to 1332 bytes after the SPI.
	size_t used = out.size() - 4;
	if (used + 4 <= 1332)
		AppendElement(out, 0x5886, request.padding, 1332 - used - 4);
	return out;
}

// The element with this tag in the run of elements, or NULL.
static const uint8_t *FindElement(const uint8_t *data, size_t length, uint16_t tag, size_t *elementLength)
{
	size_t at = 0;
	while (at + 4 <= length)
	{
		size_t n = Get16(data + at + 2);
		if (n < 4 || at + n > length)
			return NULL;
		if (Get16(data + at) == tag)
		{
			*elementLength = n;
			return data + at;
		}
		at += n;
	}
	return NULL;
}

static bool ElementsWellFormed(const uint8_t *data, size_t length)
{
	size_t at = 0;
	while (at < length)
	{
		if (length - at < 4)
			return false;
		size_t n = Get16(data + at + 2);
		if (n < 4 || n > length - at)
			return false;
		at += n;
	}
	return true;
}

// The AP-REP: the authenticator time it answers (one of times) and the
// 20-byte HMAC in its subkey.
static bool ReadApReply(const uint8_t *data, size_t length, const uint8_t sessionKey[16], const uint64_t *times,
                        int timeCount, uint64_t *matched, uint8_t hmac[20])
{
	XlDerItem outer, seq, field, encrypted, cipher;
	int64_t value;
	if (!XlDerParse(data, length, &outer) || outer.tag != XL_DER_APPLICATION(15) || !XlDerInner(outer, &seq) ||
	    !XlDerField(seq, 0, &field) || !XlDerGetInteger(field, &value) || value != 5 ||
	    !XlDerField(seq, 1, &field) || !XlDerGetInteger(field, &value) || value != 15 ||
	    !XlDerField(seq, 2, &encrypted) || !XlDerField(encrypted, 2, &cipher) || cipher.length < 24)
		return false;
	XlBytes plain(cipher.length - 24);
	if (plain.empty() || !XlRc4HmacDecrypt(sessionKey, 12, cipher.data, cipher.length, &plain[0]))
		return false;
	XlDerItem part, inner, subkey;
	uint64_t seconds;
	int64_t usec;
	if (!XlDerParse(&plain[0], plain.size(), &part) || part.tag != XL_DER_APPLICATION(27) ||
	    !XlDerInner(part, &inner) || !XlDerField(inner, 0, &field) || !XlDerGetTime(field, &seconds) ||
	    !XlDerField(inner, 1, &field) || !XlDerGetInteger(field, &usec))
		return false;
	int i;
	for (i = 0; i < timeCount; i++)
	{
		if (times[i] / 10000000 == seconds / 10000000 && (int64_t)(times[i] / 10 % 1000000) == usec)
			break;
	}
	if (i == timeCount)
		return false;
	*matched = times[i];
	if (!XlDerField(inner, 2, &subkey) || !XlDerField(subkey, 0, &field) || !XlDerGetInteger(field, &value) ||
	    value != -131 || !XlDerField(subkey, 1, &field) || field.tag != XL_DER_OCTET_STRING || field.length != 20)
		return false;
	memcpy(hmac, field.data, 20);
	return true;
}

static void DesCbc(const uint8_t *key, int triple, int encrypt, const uint8_t iv[8], uint8_t *data, size_t length)
{
	XlDesKey des;
	XlDesSetKey(&des, key, triple);
	uint8_t feedback[8];
	memcpy(feedback, iv, 8);
	XlDesCbc(&des, encrypt, data, length, feedback);
}

bool XlParseKeyExReply(const uint8_t *data, size_t length, const uint8_t sessionKey[16], uint32_t spi,
                       const uint8_t nonce[8], const uint8_t dhSecret[XL_DH_SIZE], const uint64_t *times,
                       int timeCount, XlKeyExReply *reply)
{
	if (length < 4 + 64 || Get32(data) != 0)
		return false;
	const uint8_t *payload = data + 4;
	size_t size = length - 4;
	if (!ElementsWellFormed(payload, size) || Get16(payload) != 0x5803 || Get16(payload + 2) < 64)
		return false;
	const uint8_t *header = payload;
	reply->gatewaySpi = Get32(header + 12);
	if (Get32(header + 8) != spi || (reply->gatewaySpi & 0xFFFFFF00) == 0 || (reply->gatewaySpi & 0xFF) != 0 ||
	    memcmp(header + 16, nonce, 8) != 0)
		return false;
	memcpy(reply->gatewayNonce, header + 24, 8);
	reply->flags = (uint16_t)Get16(header + 6);
	int triple;
	if (reply->flags & 1)
		triple = 0;
	else if (reply->flags & 2)
		triple = 1;
	else
		return false;

	size_t n;
	const uint8_t *value = FindElement(payload, size, 0x5880, &n);
	if (value == NULL || n != 4 + XL_DH_SIZE || XlDhValueInvalid(value + 4))
		return false;
	memcpy(reply->dhValue, value + 4, XL_DH_SIZE);
	// The AP-REP: last, signing everything before it.
	const uint8_t *apRep = FindElement(payload, size, 0x5883, &n);
	if (apRep == NULL || apRep + n != payload + size)
		return false;
	uint8_t hmac[20], expected[20];
	if (!ReadApReply(apRep + 4, n - 4, sessionKey, times, timeCount, &reply->matchedTime, hmac))
		return false;
	XlHmacSha1(sessionKey, 16, payload, (size_t)(apRep - payload), NULL, 0, expected);
	if (memcmp(hmac, expected, 20) != 0)
		return false;

	uint8_t shared[XL_DH_SIZE];
	XlDhShared(dhSecret, reply->dhValue, shared);
	XlDeriveXspKeys(sessionKey, shared, nonce, reply->gatewayNonce, &reply->send, &reply->receive);
	reply->send.triple = reply->receive.triple = triple;
	// The settings: always triple DES (CXnIp::CryptDes with 24 bytes).
	memcpy(reply->settings, header + 32, 32);
	DesCbc(reply->receive.desKey, 1, 0, reply->gatewayNonce, reply->settings, 32);
	if (Get16(reply->settings + 30) != 0)
		return false;
	reply->config.clear();
	const uint8_t *config = FindElement(payload, size, 0x5887, &n);
	if (config != NULL && n >= 0x11C && n <= 0x91C && ((n - 4) & 7) == 0)
	{
		reply->config.assign(config + 4, config + n);
		DesCbc(reply->receive.desKey, 1, 0, reply->gatewayNonce, &reply->config[0], reply->config.size());
	}
	return true;
}

// ---- XSP ----
//
// A packet's kind is 0 (a gateway message) or the transport (1 TCP, 4 UDP)
// plus how the ports are written: 0 both 1000, 1 a byte each (the port
// less 1000), 2 a WORD each. After the data come the "extra" bytes: the
// ports, then for TCP 12 bytes of its header (sequence, acknowledgment,
// header length, flags, window; network order). The body (the data, zero
// padding, then as many of the extra bytes as fit in the padding) is
// encrypted; the rest of the extra bytes follow it in the clear, then the
// sequence number's low WORD and the HMAC: of the clear bytes, {low WORD,
// high WORD, the SPI with its flags, 0} cut to the clear bytes' length + 8
// rounded up to 4, then the body.

void XlXspPacketInit(XlXspPacket *packet, int type)
{
	packet->type = type;
	packet->sourcePort = packet->destPort = 0;
	packet->tcpSequence = packet->tcpAck = 0;
	packet->tcpHeaderLength = 20;
	packet->tcpFlags = 0;
	packet->tcpWindow = 0;
	packet->data.clear();
}

static void PutBe16(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}

static void PutBe32(uint8_t *p, uint32_t v)
{
	PutBe16(p, v >> 16);
	PutBe16(p + 2, v);
}

static uint32_t GetBe16(const uint8_t *p)
{
	return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t GetBe32(const uint8_t *p)
{
	return (GetBe16(p) << 16) | GetBe16(p + 2);
}

static void XspHmac(const XlXspKeys &keys, uint32_t spiField, uint32_t sequence, const uint8_t *clear,
                    size_t clearLength, const uint8_t *body, size_t length, uint8_t mac[10])
{
	uint8_t first[32];
	memset(first, 0, sizeof(first));
	memcpy(first, clear, clearLength);
	uint8_t *tail = first + clearLength;
	Put16(tail, sequence & 0xFFFF);
	Put16(tail + 2, sequence >> 16);
	Put32(tail + 4, spiField);
	uint8_t digest[20];
	XlHmacSha1(keys.hmacKey, 16, first, (clearLength + 11) & ~(size_t)3, body, length, digest);
	memcpy(mac, digest, 10);
}

XlBytes XlXspSeal(const XlXspKeys &keys, uint32_t spi, uint32_t sequence, const XlXspPacket &packet)
{
	uint8_t extra[16];
	size_t extraLength = 0;
	int kind = 0;
	if (packet.type != XL_XSP_MESSAGE)
	{
		int mode;
		if (packet.sourcePort == 1000 && packet.destPort == 1000)
			mode = 0;
		else if (packet.sourcePort >= 1000 && packet.sourcePort <= 1255 && packet.destPort >= 1000 &&
		         packet.destPort <= 1255)
			mode = 1;
		else
			mode = 2;
		kind = packet.type + mode;
		if (mode == 1)
		{
			extra[0] = (uint8_t)(packet.sourcePort - 1000);
			extra[1] = (uint8_t)(packet.destPort - 1000);
			extraLength = 2;
		}
		else if (mode == 2)
		{
			PutBe16(extra, packet.sourcePort);
			PutBe16(extra + 2, packet.destPort);
			extraLength = 4;
		}
		if (packet.type == XL_XSP_TCP)
		{
			uint8_t *tcp = extra + extraLength;
			PutBe32(tcp, packet.tcpSequence);
			PutBe32(tcp + 4, packet.tcpAck);
			tcp[8] = (uint8_t)((packet.tcpHeaderLength / 4) << 4);
			tcp[9] = packet.tcpFlags;
			PutBe16(tcp + 10, packet.tcpWindow);
			extraLength += 12;
		}
	}
	size_t length = packet.data.size();
	int pad = (int)((8 - length % 8) % 8);
	size_t overlap = (size_t)pad < extraLength ? (size_t)pad : extraLength;
	size_t bodyLength = length + pad;
	size_t clearLength = extraLength - overlap;
	uint32_t spiField = (spi & 0xFFFFFF00) | (uint32_t)kind | ((uint32_t)pad << 5);

	XlBytes out(4 + bodyLength + clearLength + 12, 0);
	Put32(&out[0], spiField);
	uint8_t *body = &out[4];
	if (length > 0)
		memcpy(body, &packet.data[0], length);
	memcpy(body + bodyLength - overlap, extra, overlap);
	uint8_t *clear = body + bodyLength;
	memcpy(clear, extra + overlap, clearLength);
	if (bodyLength > 0)
	{
		uint8_t iv[8];
		XlXspIv(keys.ivSeed, sequence, iv);
		DesCbc(keys.desKey, keys.triple, 1, iv, body, bodyLength);
	}
	uint8_t *trailer = clear + clearLength;
	Put16(trailer, sequence & 0xFFFF);
	XspHmac(keys, spiField, sequence, clear, clearLength, body, bodyLength, trailer + 2);
	return out;
}

bool XlXspOpen(const XlXspKeys &keys, const uint8_t *data, size_t length, uint16_t sequenceHigh, uint32_t *spi,
               uint32_t *sequence, XlXspPacket *packet)
{
	if (length < 16)
		return false;
	uint32_t spiField = Get32(data);
	int kind = (int)(spiField & 0x1F);
	int pad = (int)(spiField >> 5) & 7;
	size_t after = length - 4;
	int mode = 0, type = XL_XSP_MESSAGE;
	size_t extraLength = 0;
	if (kind != 0)
	{
		mode = (kind - 1) % 3;
		type = kind - mode;
		if (type != XL_XSP_TCP && type != XL_XSP_UDP)
			return false;   // (voice and the rest: not handled)
		extraLength = 2 * mode + (type == XL_XSP_TCP ? 12 : 0);
	}
	size_t overlap = (size_t)pad < extraLength ? (size_t)pad : extraLength;
	if (after < extraLength - overlap + 12)
		return false;
	size_t bodyLength = after - 12 - (extraLength - overlap);
	if ((bodyLength & 7) != 0 || bodyLength < (size_t)pad)
		return false;
	const uint8_t *clear = data + 4 + bodyLength;
	size_t clearLength = extraLength - overlap;
	const uint8_t *trailer = clear + clearLength;
	uint32_t seq = ((uint32_t)sequenceHigh << 16) | Get16(trailer);
	uint8_t mac[10];
	XspHmac(keys, spiField, seq, clear, clearLength, data + 4, bodyLength, mac);
	if (memcmp(mac, trailer + 2, 10) != 0)
		return false;
	XlBytes body(data + 4, data + 4 + bodyLength);
	if (bodyLength > 0)
	{
		uint8_t iv[8];
		XlXspIv(keys.ivSeed, seq, iv);
		DesCbc(keys.desKey, keys.triple, 0, iv, &body[0], bodyLength);
	}
	// The padding not taken by the extra bytes: zeros.
	size_t dataLength = bodyLength - pad;
	for (size_t i = dataLength; i < bodyLength - overlap; i++)
	{
		if (body[i] != 0)
			return false;
	}
	uint8_t extra[16];
	memcpy(extra, &body[0] + bodyLength - overlap, overlap);
	memcpy(extra + overlap, clear, clearLength);
	XlXspPacketInit(packet, type);
	packet->data.assign(body.begin(), body.begin() + dataLength);
	if (type != XL_XSP_MESSAGE)
	{
		size_t at = 0;
		if (mode == 0)
			packet->sourcePort = packet->destPort = 1000;
		else if (mode == 1)
		{
			packet->sourcePort = (uint16_t)(extra[0] + 1000);
			packet->destPort = (uint16_t)(extra[1] + 1000);
			at = 2;
		}
		else
		{
			packet->sourcePort = (uint16_t)GetBe16(extra);
			packet->destPort = (uint16_t)GetBe16(extra + 2);
			at = 4;
		}
		if (type == XL_XSP_TCP)
		{
			packet->tcpSequence = GetBe32(extra + at);
			packet->tcpAck = GetBe32(extra + at + 4);
			packet->tcpHeaderLength = (uint8_t)((extra[at + 8] >> 4) * 4);
			packet->tcpFlags = extra[at + 9];
			packet->tcpWindow = (uint16_t)GetBe16(extra + at + 10);
			if (packet->tcpHeaderLength < 20 || (size_t)(packet->tcpHeaderLength - 20) > packet->data.size())
				return false;
		}
	}
	*spi = spiField & 0xFFFFFF00;
	*sequence = seq;
	return true;
}

XlBytes XlSecureMessage(uint16_t type, const XlBytes &data)
{
	XlBytes out(4);
	Put16(&out[0], type);
	Put16(&out[2], (uint32_t)(data.size() + 4));
	out.insert(out.end(), data.begin(), data.end());
	return out;
}
