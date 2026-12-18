// (Not in the original.) A small TCP for the connections the Xbox Live
// client makes through the security gateway: one connection per object, its
// segments carried in XSP packets (XlSecure.h). Enough for HTTP requests:
// the handshake, data both ways with retransmission (go-back-N), the
// window, the maximum segment size, and closing. Pure logic: segments in,
// segments out, the caller gives the time. See XlTcp.cpp.
#pragma once

#include "XlTypes.h"

#include <vector>

#include "XlSecure.h"

class XlTcpConnection
{
public:
	enum State
	{
		CLOSED,
		LISTEN,
		SYN_SENT,
		SYN_RECEIVED,
		ESTABLISHED,
		FIN_WAIT_1,
		FIN_WAIT_2,
		CLOSE_WAIT,
		CLOSING,
		LAST_ACK,
		TIME_WAIT,
	};

	XlTcpConnection();

	// Opens a connection (a SYN goes out on the next Poll), or waits for one.
	void Connect(uint16_t localPort, uint16_t remotePort, uint32_t initialSequence, uint32_t now);
	void Listen(uint16_t localPort, uint32_t initialSequence);
	// Queues data to send; closes once all of it is sent.
	void Send(const uint8_t *data, size_t length);
	void Close();
	// A segment from the other side (already checked to be for this
	// connection's ports).
	void Receive(const XlXspPacket &segment, uint32_t now);
	// The segments to send now (in order).
	void Poll(uint32_t now, std::vector<XlXspPacket> &out);
	// Data received, in order; taken by the caller.
	std::vector<uint8_t> m_received;

	State GetState() const { return m_state; }
	// Reset, or timed out (CLOSED without a clean close).
	bool Failed() const { return m_failed; }
	// The other side has closed its half (no more data will come).
	bool RemoteClosed() const { return m_remoteClosed; }
	// All sent data acknowledged.
	bool AllSent() const { return m_sendUnacknowledged == m_sendNext && m_sendBuffer.empty(); }
	uint16_t LocalPort() const { return m_localPort; }
	uint16_t RemotePort() const { return m_remotePort; }

	enum
	{
		MSS = 1304,             // what the Xbox's SYN offers
		WINDOW = 16384,
		RTO_FIRST = 1000,       // ms
		RTO_MAX = 8000,
		MAX_RETRIES = 8,
		TIME_WAIT_MS = 30000,   // (longer than the other side's retries of its FIN)
	};

private:
	XlXspPacket Segment(uint8_t flags, uint32_t sequence) const;
	void Fail();

	State m_state;
	bool m_failed;
	bool m_remoteClosed;
	bool m_closeRequested;
	uint16_t m_localPort;
	uint16_t m_remotePort;
	uint32_t m_initialSequence;
	// Sending: m_sendBuffer holds the bytes from m_sendUnacknowledged on.
	uint32_t m_sendUnacknowledged;
	uint32_t m_sendNext;
	uint32_t m_sendWindow;
	uint32_t m_mss;
	std::vector<uint8_t> m_sendBuffer;
	bool m_finSent;
	uint32_t m_finSequence;
	// Receiving.
	uint32_t m_receiveNext;
	bool m_ackDue;
	// Retransmission.
	uint32_t m_rto;
	uint32_t m_timer;          // when to retransmit (0: not running)
	int m_retries;
	uint32_t m_timeWaitEnd;
};
