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
int candidate_send(int, uint8_t *, size_t);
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
