/*
 * This file is part of NetSurf, http://www.netsurf-browser.org/
 *
 * Released under the terms of the MIT License,
 *         http://www.opensource.org/licenses/mit-license
 *
 * Copyright 2026 KolibriOS NetSurf port
 */

/**
 * \file
 * ColibriOS socket syscalls (fn 75).
 *
 * These were private to https_kolibri.c until the WebSocket client needed the
 * same five calls. They are thin enough that a header of static inlines is
 * the whole implementation -- there is nothing to link against, and every
 * caller gets the syscall inlined exactly as it did before.
 */

#ifndef NETSURF_CONTENT_FETCHERS_NSK_SOCK_H
#define NETSURF_CONTENT_FETCHERS_NSK_SOCK_H

#include "kolibrios/kolibri_time.h"

#define KAF_INET      2
#define KSOCK_STREAM  1
#define KSOCK_DGRAM   2
#define KIPPROTO_TCP  6
#define KIPPROTO_UDP  17
#define KMSG_DONTWAIT 0x40
/* recv: report how many bytes wait without taking them (the kernel copies
 * nothing and returns the count). 0 with the ring empty means the peer has
 * closed: socket_receive returns the count unconditionally once
 * SS_CANTRCVMORE is set, while a live empty socket answers -1/EWOULDBLOCK. */
#define KMSG_PEEK     0x02

/*
 * SO_NONBLOCK (kernel network/stack.inc) is passed in the socket TYPE at
 * open, not through setsockopt: socket_open() tests edx for it, moves it
 * into SOCKET.options and masks it back out of the type.
 *
 * Without it kernel tcp_connect() takes its .waitforit branch and sits in
 * socket_block() until the connection is established or TCP_time_connect
 * expires -- a multi-second stop of the whole browser inside what is meant
 * to be a non-blocking poll, and on a black-holed host the single largest
 * cost of a page load. With the flag connect() returns EINPROGRESS at once
 * and the kernel completes the handshake in the background; data written
 * meanwhile is buffered in the socket's send ring and goes out when the
 * connection comes up (socket_send_tcp writes the ring whatever the state).
 *
 * It also makes send() report EWOULDBLOCK rather than block when the
 * transmit ring is full, which every caller here already handles.
 */
#define KSO_NONBLOCK  0x80000000u

/* Raw ColibriOS errno values (kernel network/stack.inc). */
#define KE_WOULDBLOCK  6
#define KE_INPROGRESS  2
#define KE_ALREADY    10
#define KE_ISCONN     56

/** Raw errno the last syscall left in ebx. */
extern int nsk_neterr;

static inline int ks_socket(int domain, int type, int proto)
{
	int s;
	__asm__ __volatile__("int $0x40" : "=b"(nsk_neterr), "=a"(s)
			: "a"(75), "b"(0), "c"(domain), "d"(type), "S"(proto));
	return s;
}

static inline int ks_connect(int sock, const void *addr, int len)
{
	int r;
	__asm__ __volatile__("int $0x40" : "=b"(nsk_neterr), "=a"(r)
			: "a"(75), "b"(4), "c"(sock), "d"(addr), "S"(len));
	return r;
}

static inline int ks_send(int sock, const void *buf, int len, int flags)
{
	int r;
	__asm__ __volatile__("int $0x40" : "=b"(nsk_neterr), "=a"(r)
			: "a"(75), "b"(6), "c"(sock), "d"(buf), "S"(len),
			  "D"(flags));
	return r;
}

static inline int ks_recv(int sock, void *buf, int len, int flags)
{
	int r;
	__asm__ __volatile__("int $0x40" : "=b"(nsk_neterr), "=a"(r)
			: "a"(75), "b"(7), "c"(sock), "d"(buf), "S"(len),
			  "D"(flags));
	return r;
}

static inline void ks_close(int sock)
{
	int r;
	__asm__ __volatile__("int $0x40" : "=b"(nsk_neterr), "=a"(r)
			: "a"(75), "b"(1), "c"(sock));
	(void)r;
}

/**
 * The stack's DNS server (fn 76, IPv4 subfn 4), network byte order.
 *
 * Tries the same device network.obj hardcodes (1) first, then the others; a
 * device that is down answers -1 and one with no resolver configured 0.
 * Returns 0 if no device knows one.
 */
static inline unsigned int ks_dns_server(void)
{
	static const unsigned char devs[] = { 1, 0, 2, 3 };
	unsigned int i, r;

	for (i = 0; i < sizeof(devs); i++) {
		__asm__ __volatile__("int $0x40" : "=a"(r)
			: "a"(76),
			  "b"((1u << 16) | ((unsigned)devs[i] << 8) | 4));
		if (r != 0 && r != 0xFFFFFFFFu)
			return r;
	}
	return 0;
}

/** Monotonic centiseconds (fn 26.9), for stall watchdogs. */
static inline unsigned int ks_now_cs(void)
{
	return nsk_ticks_cs();
}

#endif
