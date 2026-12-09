// The parts of the macOS platform layer SDL does not cover: the menu bar, the
// Trash and the Finder, and the settings of the Metal layer. Objective-C,
// like the Metal renderer and nothing else.
#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UserNotifications/UserNotifications.h>

// Foundation has its own MIN and MAX; Wye's are the same.
#undef MIN
#undef MAX
#include "platform/window_internal.h"

static NSWindow *g_window;
static MenuEnabled g_enabled;
static void *g_user;

// Commands a system panel's text fields understand by themselves.
static SEL edit_selector(NSString *action) {
    if ([action isEqualToString:@"copy"]) return @selector(copy:);
    if ([action isEqualToString:@"cut"]) return @selector(cut:);
    if ([action isEqualToString:@"paste"]) return @selector(paste:);
    if ([action isEqualToString:@"select-all"]) return @selector(selectAll:);
    if ([action isEqualToString:@"undo"]) return NSSelectorFromString(@"undo:");
    if ([action isEqualToString:@"redo"]) return NSSelectorFromString(@"redo:");
    return NULL;
}

// A panel (the open dialog) has the keyboard, not the editor.
static bool panel_is_key(void) {
    NSWindow *key = [NSApp keyWindow];
    return key && key != g_window;
}

@interface WyeMenuTarget : NSObject <NSMenuItemValidation>
@end

@implementation WyeMenuTarget
- (void)fire:(NSMenuItem *)item {
    NSString *action = item.representedObject;
    if (panel_is_key()) {
        SEL sel = edit_selector(action);
        if (sel) [NSApp sendAction:sel to:nil from:item];
        return;
    }
    // A shortcut also reaches the application as a key event, and there the
    // keymap decides what it does: the menu only shows it.
    NSEvent *event = [NSApp currentEvent];
    if (event && event.type == NSEventTypeKeyDown) return;
    window_post_action(action.UTF8String);
}

- (BOOL)validateMenuItem:(NSMenuItem *)item {
    NSString *action = item.representedObject;
    if (panel_is_key()) return edit_selector(action) != NULL;
    return g_enabled ? g_enabled(g_user, action.UTF8String) : YES;
}
@end

static WyeMenuTarget *g_target;

static NSString *key_equivalent(u32 key) {
    unichar c = 0;
    switch (key) {
    case KEY_ENTER:
        c = '\r';
        break;
    case KEY_TAB:
        c = '\t';
        break;
    case KEY_BACKSPACE:
        c = NSBackspaceCharacter;
        break;
    case KEY_DELETE:
        c = NSDeleteFunctionKey;
        break;
    case KEY_ESCAPE:
        c = 0x1b;
        break;
    case KEY_LEFT:
        c = NSLeftArrowFunctionKey;
        break;
    case KEY_RIGHT:
        c = NSRightArrowFunctionKey;
        break;
    case KEY_UP:
        c = NSUpArrowFunctionKey;
        break;
    case KEY_DOWN:
        c = NSDownArrowFunctionKey;
        break;
    case KEY_PAGE_UP:
        c = NSPageUpFunctionKey;
        break;
    case KEY_PAGE_DOWN:
        c = NSPageDownFunctionKey;
        break;
    case KEY_HOME:
        c = NSHomeFunctionKey;
        break;
    case KEY_END:
        c = NSEndFunctionKey;
        break;
    default:
        if (key >= KEY_F1 && key <= KEY_F12)
            c = (unichar)(NSF1FunctionKey + (key - KEY_F1));
        else if (key >= 32 && key < 127)
            c = (unichar)key;
        break;
    }
    return c ? [NSString stringWithCharacters:&c length:1] : @"";
}

static NSEventModifierFlags modifier_mask(u32 mods) {
    NSEventModifierFlags mask = 0;
    if (mods & MOD_SHIFT) mask |= NSEventModifierFlagShift;
    if (mods & MOD_CTRL) mask |= NSEventModifierFlagControl;
    if (mods & MOD_ALT) mask |= NSEventModifierFlagOption;
    if (mods & MOD_SUPER) mask |= NSEventModifierFlagCommand;
    return mask;
}

// "native:hide" and the like go straight to the system.
static SEL native_selector(const char *name) {
    static const struct {
        const char *name, *selector;
    } map[] = {{"about", "orderFrontStandardAboutPanel:"},
               {"hide", "hide:"},
               {"hide-others", "hideOtherApplications:"},
               {"show-all", "unhideAllApplications:"},
               {"minimize", "performMiniaturize:"},
               {"zoom", "performZoom:"},
               {"fullscreen", "toggleFullScreen:"},
               {"front", "arrangeInFront:"}};
    for (usize i = 0; i < ARRAY_LEN(map); i++)
        if (!strcmp(name, map[i].name)) return sel_registerName(map[i].selector);
    return NULL;
}

void cocoa_set_menus(void *nswindow, const MenuItem *items, u32 count, MenuEnabled enabled,
                     void *user) {
    @autoreleasepool {
        g_window = (__bridge NSWindow *)nswindow;
        g_enabled = enabled;
        g_user = user;
        if (!g_target) g_target = [WyeMenuTarget new];
        NSMenu *bar = [[NSMenu alloc] initWithTitle:@""];
        NSMenu *parents[4] = {bar};
        for (u32 i = 0; i < count; i++) {
            const MenuItem *it = &items[i];
            u32 level = MIN(it->level, 2u);
            NSMenu *parent = parents[level];
            if (!parent) continue;
            if (it->separator) {
                [parent addItem:[NSMenuItem separatorItem]];
                continue;
            }
            NSString *title = @(it->title);
            NSMenuItem *mi = [[NSMenuItem alloc] initWithTitle:title action:NULL keyEquivalent:@""];
            bool has_children = i + 1 < count && items[i + 1].level > it->level;
            if (has_children || level == 0) {
                NSMenu *sub = [[NSMenu alloc] initWithTitle:title];
                mi.submenu = sub;
                parents[level + 1] = sub;
                if (level == 0 && [title isEqualToString:@"Window"]) [NSApp setWindowsMenu:sub];
                if (level == 0 && [title isEqualToString:@"Help"]) [NSApp setHelpMenu:sub];
            } else if (it->action && !strncmp(it->action, "native:", 7)) {
                mi.action = native_selector(it->action + 7);
                if (!strcmp(it->action, "native:about")) mi.target = NSApp;
            } else if (it->action) {
                mi.target = g_target;
                mi.action = @selector(fire:);
                mi.representedObject = @(it->action);
            }
            if (it->key && !mi.submenu) {
                mi.keyEquivalent = key_equivalent(it->key);
                mi.keyEquivalentModifierMask = modifier_mask(it->mods);
            }
            [parent addItem:mi];
        }
        [NSApp setMainMenu:bar];
    }
}

int cocoa_menu_click(const char *path) {
    @autoreleasepool {
        NSMenu *menu = [NSApp mainMenu];
        NSMenuItem *item = nil;
        for (NSString *part in [@(path) componentsSeparatedByString:@" > "]) {
            item = menu ? [menu itemWithTitle:part] : nil;
            if (!item) return 0;
            menu = item.submenu;
        }
        if (!item || item.target != g_target) return 0;
        if (![g_target validateMenuItem:item]) return 2;
        [NSApp sendAction:item.action to:item.target from:item];
        return 1;
    }
}

bool cocoa_trash(const char *path) {
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:@(path)];
        return [[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:nil error:nil];
    }
}

void cocoa_reveal(const char *path) {
    @autoreleasepool {
        [[NSWorkspace sharedWorkspace]
            activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:@(path)] ]];
    }
}

bool cocoa_scroll_is_precise(void) {
    NSEvent *event = [NSApp currentEvent];
    return event && event.type == NSEventTypeScrollWheel && event.hasPreciseScrollingDeltas;
}

u8 *cocoa_decode_image(const void *data, usize len, int *width, int *height) {
    @autoreleasepool {
        NSData *bytes = [NSData dataWithBytesNoCopy:(void *)data length:len freeWhenDone:NO];
        NSDictionary *no_cache = @{(id)kCGImageSourceShouldCache : @NO};
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)bytes,
                                                           (__bridge CFDictionaryRef)no_cache);
        CGImageRef image = src ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
        if (src) CFRelease(src);
        NSImage *vector = nil;
        size_t w = image ? CGImageGetWidth(image) : 0, h = image ? CGImageGetHeight(image) : 0;
        if (!image) {
            // SVG: drawn at twice its size, so it stays sharp on a dense display.
            vector = [[NSImage alloc] initWithData:bytes];
            w = (size_t)(vector.size.width * 2);
            h = (size_t)(vector.size.height * 2);
        }
        u8 *out = w && h && w <= 16384 && h <= 16384 ? calloc(w * h, 4) : NULL;
        if (out) {
            CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
            CGContextRef ctx = CGBitmapContextCreate(
                out, w, h, 8, w * 4, space,
                (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
            CGRect rect = CGRectMake(0, 0, (CGFloat)w, (CGFloat)h);
            if (ctx && image) {
                CGContextDrawImage(ctx, rect, image);
            } else if (ctx) {
                NSGraphicsContext *gc = [NSGraphicsContext graphicsContextWithCGContext:ctx
                                                                                flipped:NO];
                [NSGraphicsContext saveGraphicsState];
                [NSGraphicsContext setCurrentContext:gc];
                [vector drawInRect:rect];
                [NSGraphicsContext restoreGraphicsState];
            }
            CGContextRelease(ctx);
            CGColorSpaceRelease(space);
            *width = (int)w;
            *height = (int)h;
        }
        if (image) CGImageRelease(image);
        return out;
    }
}

void cocoa_layer_set_vsync(void *layer, bool vsync) {
    ((__bridge CAMetalLayer *)layer).displaySyncEnabled = vsync;
}

void cocoa_notify(const char *title, const char *body) {
    @autoreleasepool {
        // The notification centre throws for a program that is not in a bundle.
        if (![[NSBundle mainBundle] bundleIdentifier]) return;
        NSString *t = [NSString stringWithUTF8String:title];
        NSString *b = [NSString stringWithUTF8String:body];
        if (!t || !b) return;
        UNUserNotificationCenter *center = [UNUserNotificationCenter currentNotificationCenter];
        // The first call is what makes the system ask the person; later ones only
        // report what they chose.
        [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                              completionHandler:^(BOOL granted, NSError *error) {
                                  if (!granted || error) return;
                                  UNMutableNotificationContent *content =
                                      [[UNMutableNotificationContent alloc] init];
                                  content.title = t;
                                  content.body = b;
                                  UNNotificationRequest *request = [UNNotificationRequest
                                      requestWithIdentifier:[[NSUUID UUID] UUIDString]
                                                    content:content
                                                    trigger:nil];
                                  [center addNotificationRequest:request
                                           withCompletionHandler:nil];
                              }];
    }
}

void cocoa_beep(void) {
    NSBeep();
}
