// What a room adds to the network modes of net_socket.h, which includes this file last
#pragma once
#include "online.h"
#define DM_NET_VLAN ((dm_net_mode_t)3)
#define dm_net_online_enabled() (dm_net_mode() == DM_NET_ONLINE || dm_online_enabled())
static inline int dm_net_vlan(void) { return dm_net_mode() == DM_NET_VLAN; }
int dm_net_room_gone(void);                 // DM_NETWORK=vlan and the game's room was left while it runs (DM_VLAN_NETWORK with no address): it plays on with no network
static inline int dm_net_local_play(void) { return dm_net_lan_isolated() || (dm_net_vlan() && !dm_net_room_gone()); }
int *dm_net_herrno(void);   // the thread's h_errno: 0 after a lookup that answered, 1 host not found, 2 try again (no servers in this mode)
int dm_net_nameinfo(const void *address, size_t length, char *host, size_t host_size, char *service, size_t service_size, int flags);   // GetNameInfo: numbers only; an EAI code
