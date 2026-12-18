// (Not in the original.) ASN.1 DER: see XlDer.h.
#include "XlDer.h"

#include <stdio.h>
#include <string.h>

static void PutLength(XlBytes &out, size_t length)
{
	if (length < 0x80)
	{
		out.push_back((uint8_t)length);
		return;
	}
	uint8_t bytes[4];
	int n = 0;
	for (size_t v = length; v != 0; v >>= 8)
		bytes[n++] = (uint8_t)v;
	out.push_back((uint8_t)(0x80 | n));
	while (n > 0)
		out.push_back(bytes[--n]);
}

XlBytes XlDerTlv(uint8_t tag, const void *content, size_t length)
{
	XlBytes out;
	out.reserve(length + 6);
	out.push_back(tag);
	PutLength(out, length);
	const uint8_t *p = (const uint8_t *)content;
	out.insert(out.end(), p, p + length);
	return out;
}

XlBytes XlDerTlv(uint8_t tag, const XlBytes &content)
{
	return XlDerTlv(tag, content.empty() ? NULL : &content[0], content.size());
}

XlBytes XlDerInteger(int64_t value)
{
	// The fewest bytes that keep the sign.
	uint8_t bytes[8];
	for (int i = 0; i < 8; i++)
		bytes[i] = (uint8_t)(value >> (56 - i * 8));
	int first = 0;
	while (first < 7 && ((bytes[first] == 0x00 && !(bytes[first + 1] & 0x80)) ||
	                     (bytes[first] == 0xFF && (bytes[first + 1] & 0x80))))
		first++;
	return XlDerTlv(XL_DER_INTEGER, bytes + first, 8 - first);
}

XlBytes XlDerOctets(const void *data, size_t length)
{
	return XlDerTlv(XL_DER_OCTET_STRING, data, length);
}

XlBytes XlDerGeneralString(const std::string &text)
{
	return XlDerTlv(XL_DER_GENERAL_STRING, text.data(), text.size());
}

// Days since 1970-01-01 to a date (the proleptic Gregorian calendar).
static void CivilFromDays(int64_t days, int *year, int *month, int *day)
{
	days += 719468;
	int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	int64_t doe = days - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t y = yoe + era * 400;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int64_t mp = (5 * doy + 2) / 153;
	*day = (int)(doy - (153 * mp + 2) / 5 + 1);
	*month = (int)(mp < 10 ? mp + 3 : mp - 9);
	*year = (int)(y + (*month <= 2 ? 1 : 0));
}

static int64_t DaysFromCivil(int year, int month, int day)
{
	year -= month <= 2 ? 1 : 0;
	int64_t era = (year >= 0 ? year : year - 399) / 400;
	int64_t yoe = year - era * 400;
	int64_t doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static const uint64_t kUnixEpochFileTime = XL_U64(116444736000000000);

XlBytes XlDerTime(uint64_t fileTime)
{
	int64_t seconds = (int64_t)(fileTime / 10000000) - (int64_t)(kUnixEpochFileTime / 10000000);
	int64_t days = seconds >= 0 ? seconds / 86400 : (seconds - 86399) / 86400;
	int64_t rest = seconds - days * 86400;
	int year, month, day;
	CivilFromDays(days, &year, &month, &day);
	if (year > 2037)
		year = 2037;
	char text[32];
	sprintf(text, "%04d%02d%02d%02d%02d%02dZ", year, month, day, (int)(rest / 3600), (int)(rest / 60 % 60),
	        (int)(rest % 60));
	return XlDerTimeText(text);
}

XlBytes XlDerTimeText(const char *text)
{
	return XlDerTlv(XL_DER_GENERALIZED_TIME, text, strlen(text));
}

XlBytes XlDerFlags(uint32_t flags)
{
	uint8_t bytes[5] = {0, (uint8_t)(flags >> 24), (uint8_t)(flags >> 16), (uint8_t)(flags >> 8), (uint8_t)flags};
	return XlDerTlv(XL_DER_BIT_STRING, bytes, 5);
}

XlBytes XlDerContext(int n, const XlBytes &value)
{
	return XlDerTlv((uint8_t)XL_DER_CONTEXT(n), value);
}

void XlDerAppend(XlBytes &to, const XlBytes &item)
{
	to.insert(to.end(), item.begin(), item.end());
}

bool XlDerNext(const uint8_t **p, const uint8_t *end, XlDerItem *item)
{
	const uint8_t *q = *p;
	if (end - q < 2)
		return false;
	item->start = q;
	item->tag = *q++;
	if ((item->tag & 0x1F) == 0x1F)
		return false;   // (multi-byte tags aren't used)
	size_t length = *q++;
	if (length & 0x80)
	{
		int n = (int)(length & 0x7F);
		if (n == 0 || n > 4 || end - q < n)
			return false;
		length = 0;
		while (n-- > 0)
			length = (length << 8) | *q++;
	}
	if ((size_t)(end - q) < length)
		return false;
	item->data = q;
	item->length = length;
	item->size = (size_t)(q - item->start) + length;
	*p = q + length;
	return true;
}

bool XlDerParse(const uint8_t *data, size_t length, XlDerItem *item)
{
	const uint8_t *p = data;
	return XlDerNext(&p, data + length, item);
}

bool XlDerField(const XlDerItem &sequence, int n, XlDerItem *value)
{
	const uint8_t *p = sequence.data;
	const uint8_t *end = sequence.data + sequence.length;
	XlDerItem field;
	while (p < end)
	{
		if (!XlDerNext(&p, end, &field))
			return false;
		if (field.tag == XL_DER_CONTEXT(n))
			return XlDerParse(field.data, field.length, value);
	}
	return false;
}

bool XlDerInner(const XlDerItem &outer, XlDerItem *inner)
{
	return XlDerParse(outer.data, outer.length, inner);
}

bool XlDerGetInteger(const XlDerItem &item, int64_t *value)
{
	if (item.tag != XL_DER_INTEGER || item.length == 0 || item.length > 8)
		return false;
	int64_t v = (item.data[0] & 0x80) ? -1 : 0;
	for (size_t i = 0; i < item.length; i++)
		v = (int64_t)(((uint64_t)v << 8) | item.data[i]);
	*value = v;
	return true;
}

std::string XlDerGetString(const XlDerItem &item)
{
	return std::string((const char *)item.data, item.length);
}

bool XlDerGetTime(const XlDerItem &item, uint64_t *fileTime)
{
	if (item.tag != XL_DER_GENERALIZED_TIME || item.length < 15)
		return false;
	int f[6];
	const int widths[6] = {4, 2, 2, 2, 2, 2};
	const uint8_t *p = item.data;
	for (int i = 0; i < 6; i++)
	{
		f[i] = 0;
		for (int d = 0; d < widths[i]; d++, p++)
		{
			if (*p < '0' || *p > '9')
				return false;
			f[i] = f[i] * 10 + (*p - '0');
		}
	}
	int64_t seconds = DaysFromCivil(f[0], f[1], f[2]) * 86400 + f[3] * 3600 + f[4] * 60 + f[5];
	*fileTime = (uint64_t)(seconds * 10000000) + kUnixEpochFileTime;
	return true;
}
