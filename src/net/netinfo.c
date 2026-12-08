#include "net/netinfo.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <stdlib.h>
#include <string.h>

int netinfo_query(net_info *out) {
  memset(out, 0, sizeof(*out));

  DWORD sz = sizeof(out->hostname);
  if (!GetComputerNameExA(ComputerNameDnsHostname, out->hostname, &sz))
    strcpy(out->hostname, "remoteplay-pc");

  ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
  ULONG len = 32 * 1024;
  IP_ADAPTER_ADDRESSES *list = NULL;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int tries = 0; tries < 3 && rc == ERROR_BUFFER_OVERFLOW; tries++) {
    free(list);
    list = (IP_ADAPTER_ADDRESSES *) malloc(len);
    if (!list) return -1;
    rc = GetAdaptersAddresses(AF_INET, flags, NULL, list, &len);
  }
  if (rc != NO_ERROR) {
    free(list);
    return -1;
  }

  net_addr tmp[NETINFO_MAX_ADDRS];
  int n = 0;
  for (IP_ADAPTER_ADDRESSES *a = list; a && n < NETINFO_MAX_ADDRS; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp) continue;
    if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
    for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress;
         u && n < NETINFO_MAX_ADDRS; u = u->Next) {
      struct sockaddr_in *sin = (struct sockaddr_in *) u->Address.lpSockaddr;
      if (sin->sin_family != AF_INET) continue;
      const unsigned char *b = (const unsigned char *) &sin->sin_addr;
      if (b[0] == 127 || (b[0] == 169 && b[1] == 254)) continue;
      net_addr *d = &tmp[n++];
      memset(d, 0, sizeof(*d));
      inet_ntop(AF_INET, &sin->sin_addr, d->ip, sizeof(d->ip));
      WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, d->adapter,
                          sizeof(d->adapter), NULL, NULL);
      d->has_gateway = a->FirstGatewayAddress != NULL;
    }
  }
  free(list);

  // com gateway primeiro (ordem estavel)
  for (int pass = 1; pass >= 0; pass--)
    for (int i = 0; i < n; i++)
      if (tmp[i].has_gateway == pass) out->addrs[out->count++] = tmp[i];
  return 0;
}

const char *netinfo_primary_ip(const net_info *ni) {
  if (ni->count > 0 && ni->addrs[0].has_gateway) return ni->addrs[0].ip;
  return ni->count > 0 ? ni->addrs[0].ip : NULL;
}
