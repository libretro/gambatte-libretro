#include "link_serial.h"

#include <string.h>

#include "gambatte_log.h"

/* Ticks in a serial transfer at normal speed and at the Game Boy Color's
 * 262144 Hz rate: gambatte's 4096 and 128 cycles, in link ticks. */
#define LINK_XFER_NORMAL ((uint64_t)8192)
#define LINK_XFER_FAST ((uint64_t)256)

/* How far ahead a machine promises to originate nothing. A clock lands a
 * horizon late and its reply a horizon after that, and the reply has to
 * land inside the transfer: 32 leaves a double speed fast transfer, 128
 * ticks, room for both and an instruction. An idle cable promises far
 * less often. */
#define LINK_HORIZON_IN_USE ((uint64_t)32)
#define LINK_HORIZON_IDLE ((uint64_t)2048)

/* How long after its last clock the cable counts as in use. */
#define LINK_IN_USE_HOLD ((uint64_t)1048576)

/* How much earlier than the clocking end's transfer end a reply must
 * land: covers where a chunk ends against the cycle it reports. */
#define LINK_REPLY_MARGIN ((uint64_t)8)

/* Bus messages, 8 bytes, packed by hand: see PROTOCOLS.md, gb-sio. */
enum
{
	LS_STATE = 1,
	LS_CLOCK,
	LS_REPLY
};

enum
{
	LS_FLAG_ARMED = 1,
	LS_FLAG_FAST = 2
};

#define LS_MSG_SIZE 8

LinkSerial::LinkSerial()
	: LinkPortBase(RETRO_LINK_PROTOCOL_GB_SIO, LINK_SERIAL_CLOCK_RATE,
	               "Link cable", "machine(s) on the wire")
	, doubleSpeed_(false)
	, atStart_(false)
	, checkable_(false)
	, horizon_(LINK_HORIZON_IDLE)
	, fastSeen_(false)
	, lastClock_(0)
	, clockSeen_(false)
	, peerArmed_(false)
	, selfArmed_(false)
	, lastFlags_(0)
	, published_(false)
	, busyUntil_(0)
	, busy_(false)
	, clockReady_(false)
	, clockAt_(0)
	, clockEnd_(0)
	, clockSb_(0xFF)
	, clockSeq_(0)
	, clockFast_(false)
	, seq_(0)
	, xfer_(false)
	, xferSeq_(0)
	, xferEnd_(0)
	, replied_(false)
	, reply_(0xFF)
	, pendingCount_(0)
{
	memset(pending_, 0, sizeof(pending_));
}

LinkSerial::~LinkSerial()
{
	stop();
}

void LinkSerial::attached()
{
	fastSeen_ = false;
	clockSeen_ = false;
	peerArmed_ = false;
	selfArmed_ = false;
	pendingCount_ = 0;
	published_ = false;
	clockReady_ = false;
	busy_ = false;
	xfer_ = false;
}

void LinkSerial::detached()
{
	pendingCount_ = 0;
	clockReady_ = false;
	busy_ = false;
	xfer_ = false;
}

void LinkSerial::reset()
{
	/* The registers start again, and with them this machine's side of
	 * the wire; what the peer sent stays. */
	unanchor();
	published_ = false;
	busy_ = false;
	xfer_ = false;
	selfArmed_ = false;
}

uint64_t LinkSerial::transferTicks(bool fastCgb) const
{
	uint64_t ticks = fastCgb ? LINK_XFER_FAST : LINK_XFER_NORMAL;

	/* A CPU cycle is half as long in double speed. */
	return doubleSpeed_ ? (ticks >> 1) : ticks;
}

void LinkSerial::clocked(uint64_t tick)
{
	lastClock_ = tick;
	clockSeen_ = true;
	horizon_ = LINK_HORIZON_IN_USE;
}

bool LinkSerial::inUse() const
{
	return clockSeen_ && now() - lastClock_ < LINK_IN_USE_HOLD;
}

void LinkSerial::settle()
{
	if (busy_ && now() >= busyUntil_)
	{
		busy_ = false;
		published_ = false;
	}
}

void LinkSerial::wire(uint64_t tick, unsigned char type, unsigned char sb,
                      unsigned char flags, unsigned char seq, unsigned span)
{
	unsigned char msg[LS_MSG_SIZE];

	memset(msg, 0, sizeof(msg));
	msg[0] = type;
	msg[1] = (unsigned char)busIndex();
	msg[2] = sb;
	msg[3] = flags;
	msg[4] = seq;
	msg[5] = (unsigned char)(span & 0xFF);
	msg[6] = (unsigned char)(span >> 8);
	broadcast(tick, msg, sizeof(msg));
}

/* Tells the peer whether this machine waits to be clocked: SC bit 7 set
 * and no transfer shifting. Sent only when that changes, and only with a
 * peer to tell. */
void LinkSerial::publish(unsigned char sc)
{
	unsigned char flags;

	if (peers() < 2)
	{
		published_ = false;
		return;
	}

	flags = ((sc & 0x80) && !busy_) ? LS_FLAG_ARMED : 0;
	if (published_ && flags == lastFlags_)
		return;

	lastFlags_ = flags;
	published_ = true;
	wire(now() + horizon_, LS_STATE, 0, flags, 0, 0);
}

void LinkSerial::queue(const Pending &msg)
{
	/* A peer cannot send this many inside one horizon; drop rather than
	 * act early, which would depend on how many had arrived. */
	if (pendingCount_ >= PENDING_MAX)
	{
		gambatte_log(RETRO_LOG_WARN, "Link cable: inbox full, message dropped\n");
		return;
	}
	pending_[pendingCount_++] = msg;
}

void LinkSerial::apply(const Pending &msg)
{
	switch (msg.type)
	{
	case LS_STATE:
		peerArmed_ = (msg.flags & LS_FLAG_ARMED) != 0;
		break;
	case LS_CLOCK:
		clocked(msg.tick);
		clockReady_ = true;
		clockAt_ = msg.tick;
		clockEnd_ = msg.tick + msg.span;
		clockSb_ = msg.sb;
		clockSeq_ = msg.seq;
		clockFast_ = (msg.flags & LS_FLAG_FAST) != 0;
		break;
	case LS_REPLY:
		/* Only the reply to this transfer, and only inside it, which is
		 * the rule the peer answered by. */
		if (xfer_ && msg.seq == xferSeq_ && msg.tick < xferEnd_)
		{
			replied_ = true;
			reply_ = msg.sb;
		}
		break;
	default:
		break;
	}
}

void LinkSerial::applyDue()
{
	while (pendingCount_ > 0 && pending_[0].tick <= now())
	{
		apply(pending_[0]);
		memmove(&pending_[0], &pending_[1], sizeof(Pending) * (pendingCount_ - 1));
		--pendingCount_;
	}
}

void LinkSerial::received(uint64_t tick, unsigned from, const unsigned char *data, size_t len)
{
	Pending msg;

	(void)from;

	if (len != LS_MSG_SIZE)
		return;

	msg.tick = tick;
	msg.type = data[0];
	msg.sb = data[2];
	msg.flags = data[3];
	msg.seq = data[4];
	msg.span = data[5] | ((unsigned)data[6] << 8);
	queue(msg);
}

bool LinkSerial::carries(unsigned count)
{
	if (count <= 2)
		return true;

	/* A Game Boy link cable joins two; gambatte emulates no adapter. */
	gambatte_log(RETRO_LOG_WARN,
	             "Link cable: %u machines on one wire; a Game Boy link cable carries 2\n", count);
	return false;
}

void LinkSerial::membership()
{
	/* Whatever was on the wire belonged to the old cable. */
	peerArmed_ = false;
	published_ = false;
	clockReady_ = false;
	xfer_ = false;
	pendingCount_ = 0;
}

void LinkSerial::ask(uint64_t tick, uint64_t frameEnd, uint64_t &safe, uint64_t &request)
{
	horizon_ = (inUse() || fastSeen_ || peerArmed_ || selfArmed_)
		? LINK_HORIZON_IN_USE : LINK_HORIZON_IDLE;

	safe = promiseTo(tick + horizon_);

	request = tick + horizon_;
	if (request > frameEnd)
		request = frameEnd;
}

void LinkSerial::due()
{
	applyDue();
	settle();
}

/* The machine stops at a waiting message's tick and at the end of its own
 * transfer, so that each is acted on as the chunk after it starts. */
uint64_t LinkSerial::dueAt() const
{
	uint64_t at = RETRO_LINK_UNBOUNDED;

	if (pendingCount_ > 0)
		at = pending_[0].tick;
	if (busy_ && busyUntil_ < at)
		at = busyUntil_;
	return at;
}

void LinkSerial::running(uint64_t tick)
{
	LinkPortBase::running(tick);
	atStart_ = true;
	checkable_ = false;
}

void LinkSerial::stopped()
{
	LinkPortBase::stopped();
	atStart_ = false;
	checkable_ = false;
}

/* Not in the record: doubleSpeed_, atStart_ and checkable_, set before
 * they are read in every chunk, and horizon_, set at every advance. Slots
 * past pendingCount_ are written as zeros. */
void LinkSerial::saveState(LinkStateOut &out) const
{
	unsigned i;

	LinkPortBase::saveState(out);
	out.u8(fastSeen_);
	out.u64(lastClock_);
	out.u8(clockSeen_);
	out.u8(peerArmed_);
	out.u8(selfArmed_);
	out.u8(lastFlags_);
	out.u8(published_);
	out.u64(busyUntil_);
	out.u8(busy_);
	out.u8(clockReady_);
	out.u64(clockAt_);
	out.u64(clockEnd_);
	out.u8(clockSb_);
	out.u8(clockSeq_);
	out.u8(clockFast_);
	out.u8(seq_);
	out.u8(xfer_);
	out.u8(xferSeq_);
	out.u64(xferEnd_);
	out.u8(replied_);
	out.u8(reply_);
	out.u8(pendingCount_);
	for (i = 0; i < PENDING_MAX; i++)
	{
		if (i < pendingCount_)
		{
			out.u64(pending_[i].tick);
			out.u8(pending_[i].type);
			out.u8(pending_[i].sb);
			out.u8(pending_[i].flags);
			out.u8(pending_[i].seq);
			out.u32(pending_[i].span);
		}
		else
			out.zeros(8 + 4 + 4);
	}
}

void LinkSerial::loadState(LinkStateIn &in)
{
	unsigned i;

	LinkPortBase::loadState(in);
	fastSeen_ = in.u8() != 0;
	lastClock_ = in.u64();
	clockSeen_ = in.u8() != 0;
	peerArmed_ = in.u8() != 0;
	selfArmed_ = in.u8() != 0;
	lastFlags_ = in.u8();
	published_ = in.u8() != 0;
	busyUntil_ = in.u64();
	busy_ = in.u8() != 0;
	clockReady_ = in.u8() != 0;
	clockAt_ = in.u64();
	clockEnd_ = in.u64();
	clockSb_ = in.u8();
	clockSeq_ = in.u8();
	clockFast_ = in.u8() != 0;
	seq_ = in.u8();
	xfer_ = in.u8() != 0;
	xferSeq_ = in.u8();
	xferEnd_ = in.u64();
	replied_ = in.u8() != 0;
	reply_ = in.u8();
	pendingCount_ = in.u8();
	if (pendingCount_ > PENDING_MAX)
		pendingCount_ = PENDING_MAX;
	for (i = 0; i < PENDING_MAX; i++)
	{
		pending_[i].tick = in.u64();
		pending_[i].type = in.u8();
		pending_[i].sb = in.u8();
		pending_[i].flags = in.u8();
		pending_[i].seq = in.u8();
		pending_[i].span = in.u32() & 0xFFFF;
	}
}

void LinkSerial::forget()
{
	/* The registers are another state's, and what the peer said was said
	 * to the machine that is gone. */
	reset();
	peerArmed_ = false;
	clockReady_ = false;
	pendingCount_ = 0;
}

void LinkSerial::tick(unsigned long cc, bool doubleSpeed, unsigned char sb, unsigned char sc)
{
	(void)sb;

	if (!inChunk())
		return;

	checkable_ = atStart_;
	atStart_ = false;
	doubleSpeed_ = doubleSpeed;
	selfArmed_ = (sc & 0x80) != 0;
	note(cc, doubleSpeed);
	publish(sc);
}

/* A peer's clock, taken as the first report of the chunk it lands in. */
bool LinkSerial::check(unsigned char out, unsigned char &in, bool &fastCgb)
{
	uint64_t reply;

	if (!inChunk() || !checkable_)
		return false;
	checkable_ = false;

	if (peers() < 2 || !clockReady_ || now() < clockAt_)
		return false;

	clockReady_ = false;

	/* Too late for the clocking end to shift the reply in: this machine
	 * takes no part, and the other reads an open line. */
	reply = stampFor(now() + horizon_);
	if (reply + LINK_REPLY_MARGIN >= clockEnd_)
		return false;

	wire(reply, LS_REPLY, out, 0, clockSeq_, 0);

	in = clockSb_;
	fastCgb = clockFast_;
	fastSeen_ = clockFast_;

	busy_ = true;
	busyUntil_ = now() + transferTicks(clockFast_);
	published_ = false;
	publish(0);
	return true;
}

/* Memory calls drive() instead. */
unsigned char LinkSerial::send(unsigned char data, bool fastCgb)
{
	(void)data;
	(void)fastCgb;
	return 0xFF;
}

unsigned char LinkSerial::drive(unsigned long cc, unsigned long end,
                                bool doubleSpeed, unsigned char data, bool fastCgb)
{
	uint64_t stamp, span;

	if (!inChunk() || peers() < 2)
		return 0xFF;

	doubleSpeed_ = doubleSpeed;
	note(cc, doubleSpeed);
	applyDue();
	fastSeen_ = fastCgb;
	clocked(now());

	stamp = stampFor(now() + horizon_);
	xfer_ = true;
	xferSeq_ = ++seq_;
	xferEnd_ = now() + ((uint64_t)(end - cc) << (doubleSpeed ? 0 : 1));
	replied_ = false;
	span = xferEnd_ > stamp ? xferEnd_ - stamp : 0;
	if (span > 0xFFFF)
		span = 0xFFFF;

	wire(stamp, LS_CLOCK, data, fastCgb ? LS_FLAG_FAST : 0, xferSeq_, (unsigned)span);

	busy_ = true;
	busyUntil_ = xferEnd_;
	published_ = false;
	publish(0);

	/* An open line until the reply lands. */
	return 0xFF;
}

bool LinkSerial::incoming(unsigned long cc, bool doubleSpeed, unsigned char &in)
{
	bool had;

	if (!xfer_ || !inChunk())
		return false;

	note(cc, doubleSpeed);
	applyDue();
	had = replied_;
	if (had)
		in = reply_;
	if (now() >= xferEnd_)
		xfer_ = false;
	return had;
}
