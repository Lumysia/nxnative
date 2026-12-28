// A long menu of the game window, folded into submenus as a front end laid it out (front_mac.m includes it: the Amiibo and Cheats menus).
// The layout is a JSON array of rows, each an object with one of: "heading" (a title over the rows after it), "item" (the key of one of the menu's items),
// "menu" (a submenu's title, its rows in "rows"). The front end alone decides on groups and titles; this only places the items, whose keys are their
// representedObject (a string, or a file's URL: its name). Without a layout the menu stays the flat list it was
#pragma once
#import <Cocoa/Cocoa.h>

#define MENU_FOLD_TOP 24   // at most this many new or switched-on items are repeated above the submenus

static NSString *menu_fold_key(NSMenuItem *it) {
    id o = it.representedObject;
    NSString *k = [o isKindOfClass:NSURL.class] ? ((NSURL *)o).lastPathComponent : [o isKindOfClass:NSString.class] ? o : nil;
    return k.precomposedStringWithCanonicalMapping;
}

static NSMenuItem *menu_fold_heading(NSString *title) {
    if (@available(macOS 14.0, *)) return [NSMenuItem sectionHeaderWithTitle:title];
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    it.enabled = NO;
    return it;
}

static NSMenuItem *menu_fold_submenu(NSString *title, NSArray<NSMenuItem *> *items) {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    NSMenu *sub = [[NSMenu alloc] initWithTitle:title];
    sub.autoenablesItems = NO;
    for (NSMenuItem *i in items) {
        [sub addItem:i];
        if (i.state == NSControlStateValueOn) it.state = NSControlStateValueOn;   // a closed submenu shows that something in it is on
    }
    it.submenu = sub;
    return it;
}

// The rows as menu items, taken out of `left`; `on` collects the switched-on items that went into a submenu
static NSArray<NSMenuItem *> *menu_fold_rows(id rows, NSMutableDictionary<NSString *, NSMenuItem *> *left, NSMutableArray<NSMenuItem *> *on, int depth) {
    NSMutableArray<NSMenuItem *> *out = [NSMutableArray array];
    if (![rows isKindOfClass:NSArray.class] || depth > 4) return out;
    NSString *heading = nil;   // added with the first row under it, so a heading over nothing never shows
    BOOL plain = NO;
    for (NSDictionary *row in rows) {
        if (![row isKindOfClass:NSDictionary.class]) continue;
        NSString *h = row[@"heading"], *key = row[@"item"], *title = row[@"menu"];
        NSMenuItem *it = nil;
        if ([h isKindOfClass:NSString.class]) { heading = h; continue; }
        if ([key isKindOfClass:NSString.class]) {
            key = key.precomposedStringWithCanonicalMapping;
            it = left[key];
            if (!it) continue;   // not there any more
            [left removeObjectForKey:key];
            if (depth && it.state == NSControlStateValueOn) [on addObject:it];
        } else if ([title isKindOfClass:NSString.class]) {
            NSArray<NSMenuItem *> *inside = menu_fold_rows(row[@"rows"], left, on, depth + 1);
            if (!inside.count) continue;
            it = menu_fold_submenu(title, inside);
        } else continue;
        if (heading) { [out addObject:menu_fold_heading(heading)]; heading = nil; }
        else if (it.submenu && plain) [out addObject:NSMenuItem.separatorItem];
        plain = !it.submenu;
        [out addObject:it];
    }
    return out;
}

// Fold the menu's items from `first` on by the layout in the file at `path`. Items it doesn't know are new and come first; rows that can't be
// clicked (labels, master codes) go into a submenu of their own, and the flat list's section titles (no key) go, since the submenus have them
static void menu_fold(NSMenu *menu, NSInteger first, NSString *path) {
    NSData *data = path ? [NSData dataWithContentsOfFile:path] : nil;
    id rows = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL] : nil;
    if (![rows isKindOfClass:NSArray.class] || !((NSArray *)rows).count) return;
    NSMutableArray<NSString *> *order = [NSMutableArray array];
    NSMutableDictionary<NSString *, NSMenuItem *> *left = [NSMutableDictionary dictionary];
    while (menu.numberOfItems > first) {
        NSMenuItem *it = [menu itemAtIndex:first];
        [menu removeItemAtIndex:first];
        NSString *key = menu_fold_key(it);
        if (!key || left[key]) continue;
        left[key] = it; [order addObject:key];
    }
    NSMutableArray<NSMenuItem *> *on = [NSMutableArray array], *new = [NSMutableArray array], *fixed = [NSMutableArray array];
    NSArray<NSMenuItem *> *folded = menu_fold_rows(rows, left, on, 0);
    for (NSString *key in order) {
        NSMenuItem *it = left[key];
        if (it) [it.action ? new : fixed addObject:it];
    }
    if (on.count && on.count <= MENU_FOLD_TOP) {
        for (NSMenuItem *it in on) [menu addItem:[it copy]];
        [menu addItem:NSMenuItem.separatorItem];
    }
    if (new.count > MENU_FOLD_TOP) [menu addItem:menu_fold_submenu(@"New", new)];
    else if (new.count) {
        [menu addItem:menu_fold_heading(@"New")];
        for (NSMenuItem *it in new) [menu addItem:it];
    }
    if (new.count) [menu addItem:NSMenuItem.separatorItem];
    for (NSMenuItem *it in folded) [menu addItem:it];
    if (fixed.count) [menu addItem:menu_fold_submenu(@"Notes and Master Codes", fixed)];
}
