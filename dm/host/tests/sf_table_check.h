// Checks a command table and those of the objects it returns: no line hides a later one. For tests that include hle_sf.c and define CHECK(condition, what)
#pragma once
#include <stdio.h>
#include <string.h>
static void check_table(const sf_iface *s, int depth) {
    char msg[96];
    snprintf(msg, sizeof msg, "%s: the interface names end", s->name);
    CHECK(strlen(s->name) < 16 && depth < 8, msg);
    for (unsigned i = 0; i < s->ncmds; i++) {
        unsigned first = s->cmds[i].id, last = s->cmds[i].last ? s->cmds[i].last : first;
        snprintf(msg, sizeof msg, "%s: command %u is reached and its range is in order", s->name, first);
        int shadowed = last < first;
        for (unsigned k = 0; k < i; k++) shadowed |= s->cmds[k].id <= first && (s->cmds[k].last ? s->cmds[k].last : s->cmds[k].id) >= last;
        CHECK(!shadowed, msg);
        if (s->cmds[i].object && depth < 8) check_table(s->cmds[i].object, depth + 1);
    }
}
static inline unsigned check_tables(void) {   // every service linked into the test
    unsigned long n;
    const sf_service_ent *services = sf_registered(&n);
    unsigned tables = 0;
    for (unsigned long k = 0; k < n; k++) if (services[k].iface) { tables++; check_table(services[k].iface, 0); }
    return tables;
}
