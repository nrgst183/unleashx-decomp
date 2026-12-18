// (Not in the original.) A small TCP: see XlTcp.h. The segments go in XSP
// packets, whose HMAC already protects them, so there's no checksum; the
// SYN offers a maximum segment size of 1304, as the Xbox's does.
#include "XlTcp.h"

#include <string.h>

static bool Before(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) < 0;
}

static bool AtOrBefore(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) <= 0;
}

XlTcpConnection::XlTcpConnection()
    : m_state(CLOSED), m_failed(false), m_remoteClosed(false), m_closeRequested(false), m_localPort(0),
      m_remotePort(0), m_initialSequence(0), m_sendUnacknowledged(0), m_sendNext(0), m_sendWindow(0), m_mss(536),
      m_finSent(false), m_finSequence(0), m_receiveNext(0), m_ackDue(false), m_rto(RTO_FIRST), m_timer(0),
      m_retries(0), m_timeWaitEnd(0)
{
}

void XlTcpConnection::Connect(uint16_t localPort, uint16_t remotePort, uint32_t initialSequence, uint32_t)
{
	*this = XlTcpConnection();
	m_localPort = localPort;
	m_remotePort = remotePort;
	m_initialSequence = initialSequence;
	m_sendUnacknowledged = m_sendNext = initialSequence;
	m_state = SYN_SENT;
}

void XlTcpConnection::Listen(uint16_t localPort, uint32_t initialSequence)
{
	*this = XlTcpConnection();
	m_localPort = localPort;
	m_initialSequence = initialSequence;
	m_sendUnacknowledged = m_sendNext = initialSequence;
	m_state = LISTEN;
}

void XlTcpConnection::Send(const uint8_t *data, size_t length)
{
	m_sendBuffer.insert(m_sendBuffer.end(), data, data + length);
}

void XlTcpConnection::Close()
{
	m_closeRequested = true;
}

void XlTcpConnection::Fail()
{
	m_state = CLOSED;
	m_failed = true;
	m_timer = 0;
}

// The MSS option, if the segment has one.
static uint32_t ReadMss(const XlXspPacket &segment, uint32_t fallback)
{
	size_t options = segment.tcpHeaderLength - 20;
	for (size_t i = 0; i < options && i < segment.data.size();)
	{
		uint8_t kind = segment.data[i];
		if (kind == 0)
			break;
		if (kind == 1)
		{
			i++;
			continue;
		}
		if (i + 1 >= options)
			break;
		uint8_t length = segment.data[i + 1];
		if (length < 2)
			break;
		if (kind == 2 && length == 4 && i + 3 < options)
		{
			uint32_t mss = ((uint32_t)segment.data[i + 2] << 8) | segment.data[i + 3];
			return mss > 64 && mss < 1304 ? mss : 1304;
		}
		i += length;
	}
	return fallback;
}

void XlTcpConnection::Receive(const XlXspPacket &segment, uint32_t now)
{
	if (segment.type != XL_XSP_TCP || m_state == CLOSED)
		return;
	uint8_t flags = segment.tcpFlags;
	if (flags & XL_TCP_RST)
	{
		if (m_state != LISTEN)
			Fail();
		return;
	}
	size_t optionLength = segment.tcpHeaderLength - 20;
	const uint8_t *payload = segment.data.empty() ? NULL : &segment.data[0] + optionLength;
	size_t payloadLength = segment.data.size() - optionLength;

	if (m_state == LISTEN)
	{
		if (!(flags & XL_TCP_SYN))
			return;
		m_remotePort = segment.sourcePort;
		m_receiveNext = segment.tcpSequence + 1;
		m_mss = ReadMss(segment, 536);
		m_sendWindow = segment.tcpWindow;
		m_state = SYN_RECEIVED;
		return;
	}
	if (m_state == SYN_SENT)
	{
		if ((flags & (XL_TCP_SYN | XL_TCP_ACK)) != (XL_TCP_SYN | XL_TCP_ACK) ||
		    segment.tcpAck != m_initialSequence + 1)
			return;
		m_receiveNext = segment.tcpSequence + 1;
		m_mss = ReadMss(segment, 536);
		m_sendUnacknowledged = m_sendNext = segment.tcpAck;
		m_sendWindow = segment.tcpWindow;
		m_state = ESTABLISHED;
		m_ackDue = true;
		m_timer = 0;
		m_retries = 0;
		m_rto = RTO_FIRST;
		return;
	}
	if (flags & XL_TCP_SYN)
	{
		// (A SYN again: our answer was lost. Acknowledge it again.)
		m_ackDue = true;
		return;
	}

	if (flags & XL_TCP_ACK)
	{
		uint32_t ack = segment.tcpAck;
		if (m_state == SYN_RECEIVED && ack == m_initialSequence + 1)
		{
			m_state = ESTABLISHED;
			m_sendUnacknowledged = m_sendNext = ack;
			m_timer = 0;
		}
		else if (Before(m_sendUnacknowledged, ack) && AtOrBefore(ack, m_sendNext))
		{
			uint32_t acked = ack - m_sendUnacknowledged;
			size_t dataAcked = acked < m_sendBuffer.size() ? acked : m_sendBuffer.size();
			m_sendBuffer.erase(m_sendBuffer.begin(), m_sendBuffer.begin() + dataAcked);
			m_sendUnacknowledged = ack;
			m_retries = 0;
			m_rto = RTO_FIRST;
			m_timer = m_sendUnacknowledged != m_sendNext ? now + m_rto : 0;
			if (m_finSent && ack == m_finSequence + 1)
			{
				if (m_state == FIN_WAIT_1)
					m_state = FIN_WAIT_2;
				else if (m_state == CLOSING)
				{
					m_state = TIME_WAIT;
					m_timeWaitEnd = now + TIME_WAIT_MS;
				}
				else if (m_state == LAST_ACK)
				{
					m_state = CLOSED;
					m_timer = 0;
				}
			}
		}
		m_sendWindow = segment.tcpWindow;
	}

	bool inOrder = segment.tcpSequence == m_receiveNext;
	if (payloadLength > 0)
	{
		if (inOrder && (m_state == ESTABLISHED || m_state == FIN_WAIT_1 || m_state == FIN_WAIT_2))
		{
			m_received.insert(m_received.end(), payload, payload + payloadLength);
			m_receiveNext += (uint32_t)payloadLength;
		}
		m_ackDue = true;   // (out of order: a duplicate ACK; it'll come again)
	}
	if ((flags & XL_TCP_FIN) && inOrder && !m_remoteClosed)
	{
		m_receiveNext++;
		m_remoteClosed = true;
		m_ackDue = true;
		if (m_state == ESTABLISHED)
			m_state = CLOSE_WAIT;
		else if (m_state == FIN_WAIT_1)
			m_state = CLOSING;
		else if (m_state == FIN_WAIT_2)
		{
			m_state = TIME_WAIT;
			m_timeWaitEnd = now + TIME_WAIT_MS;
		}
	}
	else if (flags & XL_TCP_FIN)
		m_ackDue = true;
}

XlXspPacket XlTcpConnection::Segment(uint8_t flags, uint32_t sequence) const
{
	XlXspPacket p;
	XlXspPacketInit(&p, XL_XSP_TCP);
	p.sourcePort = m_localPort;
	p.destPort = m_remotePort;
	p.tcpSequence = sequence;
	p.tcpAck = (flags & XL_TCP_ACK) ? m_receiveNext : 0;
	p.tcpFlags = flags;
	p.tcpWindow = WINDOW;
	if (flags & XL_TCP_SYN)
	{
		static const uint8_t mss[4] = {0x02, 0x04, (uint8_t)(MSS >> 8), (uint8_t)(MSS & 0xFF)};
		p.data.assign(mss, mss + 4);
		p.tcpHeaderLength = 24;
	}
	return p;
}

void XlTcpConnection::Poll(uint32_t now, std::vector<XlXspPacket> &out)
{
	if (m_state == CLOSED || m_state == LISTEN)
		return;
	if (m_state == TIME_WAIT)
	{
		if (m_ackDue)
		{
			out.push_back(Segment(XL_TCP_ACK, m_sendNext));
			m_ackDue = false;
		}
		if ((int32_t)(now - m_timeWaitEnd) >= 0)
			m_state = CLOSED;
		return;
	}
	// A retransmission: from the first byte not acknowledged.
	if (m_timer != 0 && (int32_t)(now - m_timer) >= 0)
	{
		if (++m_retries > MAX_RETRIES)
		{
			Fail();
			return;
		}
		m_rto = m_rto * 2 > (uint32_t)RTO_MAX ? (uint32_t)RTO_MAX : m_rto * 2;
		m_sendNext = m_sendUnacknowledged;
		if (m_finSent && m_sendUnacknowledged != m_finSequence + 1)
			m_finSent = false;
		m_timer = 0;
	}
	if (m_state == SYN_SENT || m_state == SYN_RECEIVED)
	{
		if (m_sendNext == m_initialSequence)
		{
			out.push_back(Segment(m_state == SYN_SENT ? XL_TCP_SYN : (XL_TCP_SYN | XL_TCP_ACK), m_initialSequence));
			m_sendNext = m_initialSequence + 1;
			m_timer = now + m_rto;
		}
		return;
	}
	bool canSend = m_state == ESTABLISHED || m_state == CLOSE_WAIT || m_state == FIN_WAIT_1 ||
	               m_state == LAST_ACK || m_state == CLOSING;
	if (canSend)
	{
		uint32_t window = m_sendWindow > 0 ? m_sendWindow : 1;
		for (;;)
		{
			uint32_t offset = m_sendNext - m_sendUnacknowledged;
			if (offset >= m_sendBuffer.size() || offset >= window)
				break;
			uint32_t length = (uint32_t)m_sendBuffer.size() - offset;
			if (length > m_mss)
				length = m_mss;
			if (length > window - offset)
				length = window - offset;
			XlXspPacket p = Segment(XL_TCP_ACK | XL_TCP_PSH, m_sendNext);
			p.data.assign(m_sendBuffer.begin() + offset, m_sendBuffer.begin() + offset + length);
			out.push_back(p);
			m_sendNext += length;
			m_ackDue = false;
			if (m_timer == 0)
				m_timer = now + m_rto;
		}
		bool allQueued = m_sendNext - m_sendUnacknowledged == m_sendBuffer.size();
		if (m_closeRequested && allQueued && !m_finSent)
		{
			m_finSequence = m_sendNext;
			out.push_back(Segment(XL_TCP_FIN | XL_TCP_ACK, m_finSequence));
			m_sendNext++;
			m_finSent = true;
			m_ackDue = false;
			if (m_state == ESTABLISHED)
				m_state = FIN_WAIT_1;
			else if (m_state == CLOSE_WAIT)
				m_state = LAST_ACK;
			if (m_timer == 0)
				m_timer = now + m_rto;
		}
	}
	if (m_ackDue)
	{
		out.push_back(Segment(XL_TCP_ACK, m_sendNext));
		m_ackDue = false;
	}
}
