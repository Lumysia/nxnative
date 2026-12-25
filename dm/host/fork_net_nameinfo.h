// GetNameInfo (hle_net_resolve.c includes it where its own statics are in scope)
// ---------- GetNameInfo ----------
// An address as text. The host asks for no reverse records, so the host's name is its number, and a caller that takes only a name (NI_NAMEREQD) is told there is none
int dm_net_nameinfo(const void *address, size_t length, char *host, size_t host_size, char *service, size_t service_size, int flags) {
    enum { NEED_NAME = 4, TOO_SMALL = 14 };
    nx_addr from; char text[32];
    if (!address || length < sizeof from || (!host_size && !service_size)) return NX_EAI_NONAME;
    memcpy(&from, address, sizeof from);
    if (host && host_size) {
        if (flags & NEED_NAME) return NX_EAI_NONAME;
        struct in_addr ip = {from.address};
        if (!inet_ntop(AF_INET, &ip, text, sizeof text) || strlen(text) >= host_size) return TOO_SMALL;
        strcpy(host, text);
    }
    if (service && service_size) {
        snprintf(text, sizeof text, "%u", ntohs(from.port));
        if (strlen(text) >= service_size) return TOO_SMALL;
        strcpy(service, text);
    }
    return 0;
}
