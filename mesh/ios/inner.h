// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Provider sockets bypass the tunnel. Carry roster UDP through AXIS directly.
enum { SYNC_PORT = HUB_PORT - 1 };
void flow_notice(struct in_addr dest, const void *data, size_t len);
int flow_read_notice(struct sockaddr_in *from, void *data, size_t capacity);
extern uint64_t flow_sent;
int flow_latency(int i);
void flow_node_close(void);
void flow_transport_close(void);
void flow_member(const char *invitation, const uint8_t *founder);
void flow_admit(const uint8_t *key, int seconds);
void flow_admit_close(void);
