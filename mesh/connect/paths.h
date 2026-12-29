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
void protect(int fd, int f);
int inner_address(Addr *); // inside the tunnel, so never a path
void advertise(int, int, const uint8_t *);

void stun_tick(void);
int stun_receive(Addr *, const uint8_t *, size_t);
void signal_paths(void);
void signal_retry(void);
void mapping_tick(void);
void mapping_close(void);
void candidate_start(int, const uint8_t *boot, const uint8_t *key);
void candidate_tick(int, int);
int candidate_send(int, uint8_t *, size_t);
void candidate_close(void);
void offer(int, const void *, size_t);
void ice_init(void);
void ice_start(int);
void ice_close(int);
void ice_tick(int, int);
int ice_send(int, const uint8_t *, size_t);
void ice_receive(int, const uint8_t *, size_t);
