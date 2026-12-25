// Name lookups with options and by address (hle_net.c includes it where its own statics are in scope)
HLE_FORCE("_ZN2nn6socket13GetHostByNameEPKcPKNS0_14ResolverOptionEm", "name resolution with resolver options (ignored), as the call without them", void *, h_sk_GetHostByNameOpt, const char *n, const void *o, unsigned long c) { (void)o; (void)c; return dm_net_gethostbyname(n, 0); }
HLE_FORCE("_ZN2nn6socket11GetAddrInfoEPKcS2_PKNS0_8AddrInfoEPPS3_PKNS0_14ResolverOptionEm", "name resolution with resolver options (ignored), as the call without them", int, h_sk_GetAddrInfoOpt,
          const char *h, const char *s, const void *hint, void **res, const void *o, unsigned long c) {
    (void)o; (void)c; return h_sk_GetAddrInfo(h, s, hint, res);
}
// An address's name: the host asks for no reverse records, so there is none (h_errno 1, or 2 without servers), and GetNameInfo writes numbers. The resolver's own error is the thread's h_errno,
// which both getters return the address of
static void *sk_host_by_address(void) { *dm_net_herrno() = dm_net_online_enabled() ? 1 : 2; return NULL; }
#define SK_BY_ADDRESS(mangled, cname) \
    HLE_FORCE(mangled, "the name of an address: not found, the host asks for no reverse records", void *, cname, const void *a, unsigned n, int f) { (void)a; (void)n; (void)f; return sk_host_by_address(); }
SK_BY_ADDRESS("_ZN2nn6socket13GetHostByAddrEPKvji", h_sk_ByAddr)
SK_BY_ADDRESS("_ZN2nn6socket13GetHostByAddrEPKvjiPKNS0_14ResolverOptionEm", h_sk_ByAddrOpt)
SK_BY_ADDRESS("_ZN2nn6socket16GetHostEntByAddrEPKvjNS0_6FamilyE", h_sk_EntByAddr)
SK_BY_ADDRESS("_ZN2nn6socket16GetHostEntByAddrEPKvjNS0_6FamilyEPKNS0_14ResolverOptionEm", h_sk_EntByAddrOpt)
#define SK_NAME_INFO(mangled, cname, size) \
    HLE_FORCE(mangled, "an address and port as numbers", int, cname, const void *a, unsigned al, char *h, size hl, char *s, size sl, int f) { \
        if (h && hl) dm_guest_write_prepare(h, hl); \
        if (s && sl) dm_guest_write_prepare(s, sl); \
        return dm_net_nameinfo(a, al, h, hl, s, sl, f); \
    }
SK_NAME_INFO("_ZN2nn6socket11GetNameInfoEPKNS0_8SockAddrEjPcmS4_mNS0_12NameInfoFlagE", h_sk_NameInfo, unsigned long)
SK_NAME_INFO("_ZN2nn6socket11GetNameInfoEPKNS0_8SockAddrEjPcmS4_mNS0_12NameInfoFlagEPKNS0_14ResolverOptionEm", h_sk_NameInfoOpt, unsigned long)
SK_NAME_INFO("_ZN2nn6socket11GetNameInfoEPK8sockaddrjPcjS4_ji", h_sk_NameInfo4, unsigned)
SK_NAME_INFO("_ZN2nn6socket11GetNameInfoEPK8sockaddrjPcjS4_jiPKNS0_14ResolverOptionEm", h_sk_NameInfo4Opt, unsigned)
HLE_FORCE("_ZN2nn6socket9GetHErrnoEv", "the address of the resolver's error on this thread", int *, h_sk_HErrno, void) { return dm_net_herrno(); }
HLE_FORCE("_ZN2nn6socket9GetHErrorEv", "the address of the resolver's error on this thread", int *, h_sk_HError, void) { return dm_net_herrno(); }
