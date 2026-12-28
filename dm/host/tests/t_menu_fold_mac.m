// fork_menu_fold.h: a long menu placed by a front end's layout, without a window or a running application
#import "../fork_menu_fold.h"
#include <stdio.h>

static int g_bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); g_bad++; } } while (0)

static NSMenuItem *add(NSMenu *m, NSString *key, BOOL clickable) {
    NSMenuItem *it = [m addItemWithTitle:key action:clickable ? @selector(description) : nil keyEquivalent:@""];
    it.representedObject = key;
    return it;
}

static NSArray<NSString *> *titles(NSMenu *m) {
    NSMutableArray *t = [NSMutableArray array];
    for (NSMenuItem *it in m.itemArray) [t addObject:it.isSeparatorItem ? @"-" : it.title];
    return t;
}

int main(void) {
    @autoreleasepool {
        NSString *path = [NSTemporaryDirectory() stringByAppendingPathComponent:[NSString stringWithFormat:@"t_menu_fold-%d.json", getpid()]];
        NSString *layout = @"[{\"heading\":\"Lead\"},{\"item\":\"A\"},{\"menu\":\"Series\",\"rows\":[{\"item\":\"B\"},{\"menu\":\"C–D\",\"rows\":[{\"item\":\"C\"},{\"item\":\"D\"}]}]},"
                            "{\"menu\":\"Gone\",\"rows\":[{\"item\":\"X\"}]},{\"heading\":\"Nothing\"}]";
        [layout writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:NULL];
        NSMenu *m = [[NSMenu alloc] initWithTitle:@"m"];
        m.autoenablesItems = NO;
        [m addItemWithTitle:@"Kept" action:nil keyEquivalent:@""];
        [m addItemWithTitle:@"— section —" action:nil keyEquivalent:@""];
        for (NSString *k in @[@"A", @"B", @"C", @"D", @"E"]) add(m, k, YES).state = [k isEqualToString:@"D"] ? NSControlStateValueOn : NSControlStateValueOff;
        add(m, @"Credits", NO);
        menu_fold(m, 1, path);
        NSArray *want = @[@"Kept", @"D", @"-", @"New", @"E", @"-", @"Lead", @"A", @"-", @"Series", @"Notes and Master Codes"];
        CHECK([titles(m) isEqualToArray:want]);
        NSMenuItem *series = [m itemWithTitle:@"Series"];
        CHECK(series.state == NSControlStateValueOn);
        NSArray *inside = @[@"B", @"-", @"C–D"];
        CHECK([titles(series.submenu) isEqualToArray:inside]);
        CHECK([series.submenu itemWithTitle:@"C–D"].submenu.numberOfItems == 2);
        CHECK([m itemWithTitle:@"D"].action == @selector(description) && [[m itemWithTitle:@"D"].representedObject isEqual:@"D"]);

        NSMenu *flat = [[NSMenu alloc] initWithTitle:@"flat"];
        add(flat, @"B", YES); add(flat, @"A", YES);
        menu_fold(flat, 0, nil);
        menu_fold(flat, 0, @"/nonexistent/menu.json");
        [@"not a layout" writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:NULL];
        menu_fold(flat, 0, path);
        NSArray *same = @[@"B", @"A"];
        CHECK([titles(flat) isEqualToArray:same]);
        [NSFileManager.defaultManager removeItemAtPath:path error:NULL];
    }
    printf(g_bad ? "t_menu_fold_mac: %d failed\n" : "t_menu_fold_mac: ok\n", g_bad);
    return g_bad != 0;
}
