// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#pragma once
// Shared by the parts of Connect. Programs include connect.h.
#include "connect.h"
#include <axis/device.h>

extern const ConnectHost *host;
extern const Peer *peers;
extern int npeers, self;
typedef struct { int peer, up; } Relay;
extern Relay relay;
int protect(int fd, int f);
int inner_address(Addr *); // inside the tunnel, so never a path

void stun_tick(void);
int stun_receive(Addr *, const uint8_t *, size_t);
void signal_paths(int moved);
void signal_retry(void);
const char *signal_reason(int);
void connect_offered(int, const uint8_t endpoint[6]);
void connect_scattered(int, const uint8_t ip[4]);
int connect_keeps_port(int);
int own_scattered(void); // every destination sees another port of ours
int own_counting(void);  // and it is the next one
int appointment(int peer, uint8_t out[6]); // port, address. 1: ready to send, 0: wait, -1: no answer
void signal_hurry(int);
// Direct TCP for a member whose network drops UDP.
void connect_without_udp(int, const uint8_t ip[4]);
void connect_tcp_offered(int, const uint8_t endpoint[6]); // address, port
int dial_port(int);
int tcp_address(uint8_t ip[4]);
int tcp_observer(Addr *);
void candidate_met(int i, int fd, int first);
void stun_question(uint8_t request[20]);
int stun_answer(const uint8_t request[20], const uint8_t *, size_t, uint8_t out[6]); // address, port
void mapping_tick(void);
void mapping_close(void);
void mapping_hint(uint8_t endpoint[6]);
void candidate_start(int, const uint8_t *boot, const uint8_t *key);
void candidate_stream_proved(int, const Addr *);
int candidate_verified_v4(int, Addr *); // proved in this process, never a disk hint
void candidate_poll(void);
int connect_tcp_ready(int);
int candidate_direct_send(int, const void *, size_t);
void candidate_tick(int, int);
void candidate_close(void);
void candidate_refresh(void);
void offer(int, const void *, size_t);
void ice_init(void);
int ice_allowed(void);
void ice_rebind(void);
void ice_start(int);
int ice_direct(int);
void ice_close(int);
void ice_tick(int, int);
int ice_send(int, const uint8_t *, size_t);
void ice_receive(int, const uint8_t *, size_t);
