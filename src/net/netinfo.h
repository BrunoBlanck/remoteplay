#pragma once

#define NETINFO_MAX_ADDRS 16

typedef struct {
  char ip[16];          // "192.168.0.10"
  char adapter[128];    // nome amigavel do adaptador (UTF-8)
  int has_gateway;      // 1 = adaptador com gateway (provavel rede da casa)
} net_addr;

typedef struct {
  char hostname[128];   // nome do PC (DNS)
  int count;
  net_addr addrs[NETINFO_MAX_ADDRS];  // ordenados: com gateway primeiro
} net_info;

// Enumera os IPv4 ativos (sem loopback / link-local).
int netinfo_query(net_info *out);

// IP mais provavel da rede local (o 1o com gateway), ou NULL.
const char *netinfo_primary_ip(const net_info *ni);
