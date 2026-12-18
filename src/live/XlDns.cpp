// (Not in the original.) A DNS A query and its answer (RFC 1035): see
// XlDns.h.
#include "XlDns.h"

std::vector<uint8_t> XlDnsQuery(uint16_t id, const std::string &name)
{
	std::vector<uint8_t> out;
	const uint8_t header[12] = {(uint8_t)(id >> 8), (uint8_t)id, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0};
	out.insert(out.end(), header, header + 12);
	size_t start = 0;
	while (start <= name.size())
	{
		size_t dot = name.find('.', start);
		if (dot == std::string::npos)
			dot = name.size();
		size_t length = dot - start;
		if (length > 0 && length < 64)
		{
			out.push_back((uint8_t)length);
			out.insert(out.end(), name.begin() + start, name.begin() + dot);
		}
		start = dot + 1;
	}
	out.push_back(0);
	const uint8_t tail[4] = {0, 1, 0, 1};   // type A, class IN
	out.insert(out.end(), tail, tail + 4);
	return out;
}

// Past a (possibly compressed) name at *at.
static bool SkipName(const uint8_t *data, size_t length, size_t *at)
{
	size_t i = *at;
	while (i < length)
	{
		uint8_t n = data[i];
		if (n == 0)
		{
			*at = i + 1;
			return true;
		}
		if ((n & 0xC0) == 0xC0)
		{
			*at = i + 2;
			return i + 2 <= length;
		}
		i += 1 + n;
	}
	return false;
}

bool XlDnsAnswer(const uint8_t *data, size_t length, uint16_t id, std::vector<uint32_t> *addresses)
{
	addresses->clear();
	if (length < 12 || ((data[0] << 8) | data[1]) != id || !(data[2] & 0x80) || (data[3] & 0x0F) != 0)
		return false;
	int questions = (data[4] << 8) | data[5];
	int answers = (data[6] << 8) | data[7];
	size_t at = 12;
	for (int i = 0; i < questions; i++)
	{
		if (!SkipName(data, length, &at) || at + 4 > length)
			return false;
		at += 4;
	}
	for (int i = 0; i < answers; i++)
	{
		if (!SkipName(data, length, &at) || at + 10 > length)
			return false;
		int type = (data[at] << 8) | data[at + 1];
		int klass = (data[at + 2] << 8) | data[at + 3];
		size_t rdLength = (size_t)((data[at + 8] << 8) | data[at + 9]);
		at += 10;
		if (at + rdLength > length)
			return false;
		if (type == 1 && klass == 1 && rdLength == 4)
			addresses->push_back(((uint32_t)data[at] << 24) | ((uint32_t)data[at + 1] << 16) |
			                     ((uint32_t)data[at + 2] << 8) | data[at + 3]);
		at += rdLength;
	}
	return !addresses->empty();
}
