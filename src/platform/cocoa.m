// The parts of the macOS platform layer SDL does not cover: the menu bar, Wye's
// icon in it, the Trash and the Finder, and the settings of the Metal layer. Objective-C,
// like the Metal renderer and nothing else.
#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UserNotifications/UserNotifications.h>
#import <objc/runtime.h>

// Foundation has its own MIN and MAX; Wye's are the same.
#undef MIN
#undef MAX
#include "platform/window_internal.h"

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

// A panel (the open dialog) has the keyboard, not one of the editor's windows.
static bool panel_is_key(void) {
    NSWindow *key = [NSApp keyWindow];
    return key && [key isKindOfClass:[NSPanel class]];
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

// Adds the items to the menus they belong to: parents[n] takes those of level n, and an item
// with items under it becomes the parent of the next level. What is chosen goes to `target`.
static void add_items(NSMenu *__strong parents[4], const MenuItem *items, u32 count, id target) {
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
            mi.target = target;
            mi.action = @selector(fire:);
            mi.representedObject = @(it->action);
        }
        if (it->key && !mi.submenu) {
            mi.keyEquivalent = key_equivalent(it->key);
            mi.keyEquivalentModifierMask = modifier_mask(it->mods);
        }
        [parent addItem:mi];
    }
}

void cocoa_set_menus(void *nswindow, const MenuItem *items, u32 count, MenuEnabled enabled,
                     void *user) {
    @autoreleasepool {
        (void)nswindow; // the menu bar is the process's, whichever window asks
        g_enabled = enabled;
        g_user = user;
        if (!g_target) g_target = [WyeMenuTarget new];
        NSMenu *bar = [[NSMenu alloc] initWithTitle:@""];
        NSMenu *parents[4] = {bar};
        add_items(parents, items, count, g_target);
        [NSApp setMainMenu:bar];
    }
}

static TrayMenu g_tray_menu;
static void *g_tray_user;

// The menu of the icon in the menu bar: filled when it opens, so it never shows what was.
@interface WyeTray : NSObject <NSMenuDelegate>
// The open menu and the icon as drawn for cocoa_tray_picture.
@property NSBitmapImageRep *menuDrawn, *buttonDrawn;
@end

static NSStatusItem *g_tray_item;

// What a view shows, drawn by the view itself: nothing is read from the screen.
static NSBitmapImageRep *view_drawn(NSView *view) {
    NSBitmapImageRep *pixels = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    if (pixels) [view cacheDisplayInRect:view.bounds toBitmapImageRep:pixels];
    return pixels;
}

@implementation WyeTray
- (void)fire:(NSMenuItem *)item {
    // Chosen while another application may be in front: what it does shows in a window of Wye.
    [NSApp activateIgnoringOtherApps:YES];
    NSString *action = item.representedObject;
    window_post_action(action.UTF8String);
}

- (void)menuNeedsUpdate:(NSMenu *)menu {
    [menu removeAllItems];
    const MenuItem *items = NULL;
    u32 count = g_tray_menu ? g_tray_menu(g_tray_user, &items) : 0;
    NSMenu *parents[4] = {nil, menu};
    add_items(parents, items, count, self);
}

// While the menu is open: draws it, and the icon, then closes it. The menu is a window of the
// system's own, known by its class.
- (void)drawOpen:(NSTimer *)timer {
    (void)timer;
    for (NSWindow *w in [NSApp windows]) {
        if (!w.isVisible || ![NSStringFromClass([w class]) containsString:@"PopupMenu"]) continue;
        NSView *content = w.contentView;
        self.menuDrawn = view_drawn(content.superview ?: content);
    }
    self.buttonDrawn = view_drawn(g_tray_item.button);
    [g_tray_item.menu cancelTrackingWithoutAnimation];
}

// The items have no keys. Saying so keeps the system from asking for the menu, to look for
// one, at every key pressed with Cmd.
- (BOOL)menuHasKeyEquivalent:(NSMenu *)menu
                    forEvent:(NSEvent *)event
                      target:(id *)target
                      action:(SEL *)action {
    (void)menu, (void)event, (void)target, (void)action;
    return NO;
}
@end

static WyeTray *g_tray;

void cocoa_tray_show(const u8 *rgba, int size, TrayMenu menu, void *user) {
    @autoreleasepool {
        g_tray_menu = menu;
        g_tray_user = user;
        if (g_tray_item) return;
        NSBitmapImageRep *pixels =
            [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                    pixelsWide:size
                                                    pixelsHigh:size
                                                 bitsPerSample:8
                                               samplesPerPixel:4
                                                      hasAlpha:YES
                                                      isPlanar:NO
                                                colorSpaceName:NSDeviceRGBColorSpace
                                                  bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                                                   bytesPerRow:size * 4
                                                  bitsPerPixel:32];
        if (!pixels) return;
        memcpy(pixels.bitmapData, rgba, (usize)size * (usize)size * 4);
        // Two pixels to a point, so the picture is sharp on a Retina display.
        NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(size / 2.0, size / 2.0)];
        [image addRepresentation:pixels];
        image.template = YES;
        if (!g_tray) g_tray = [WyeTray new];
        g_tray_item =
            [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
        g_tray_item.button.image = image;
        g_tray_item.button.imagePosition = NSImageLeft;
        g_tray_item.button.accessibilityLabel = @"Wye";
        NSMenu *items = [[NSMenu alloc] initWithTitle:@"Wye"];
        items.delegate = g_tray;
        g_tray_item.menu = items;
    }
}

void cocoa_tray_hide(void) {
    if (!g_tray_item) return;
    [[NSStatusBar systemStatusBar] removeStatusItem:g_tray_item];
    g_tray_item = nil;
}

void cocoa_tray_set_count(u32 count) {
    if (!g_tray_item) return;
    g_tray_item.button.title = count ? [NSString stringWithFormat:@"%u", count] : @"";
}

static void draw_pixels(NSBitmapImageRep *pixels, NSRect at) {
    [pixels drawInRect:at
              fromRect:NSZeroRect
             operation:NSCompositingOperationSourceOver
              fraction:1
        respectFlipped:YES
                 hints:nil];
}

u8 *cocoa_tray_picture(int *width, int *height) {
    @autoreleasepool {
        if (!g_tray_item) return NULL;
        NSAppearance *before = NSApp.appearance;
        NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        // Opening the menu returns when it closes: the timer draws the menu while it is open,
        // then closes it. It opens in the half of the screen where the pointer is not, so
        // that the pointer is over no item and the picture is the same wherever it is.
        NSTimer *timer = [NSTimer timerWithTimeInterval:0.3
                                                 target:g_tray
                                               selector:@selector(drawOpen:)
                                               userInfo:nil
                                                repeats:NO];
        [[NSRunLoop currentRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
        NSRect screen = [NSScreen mainScreen].visibleFrame;
        bool pointer_at_left = [NSEvent mouseLocation].x < NSMidX(screen);
        NSPoint corner = {pointer_at_left ? NSMidX(screen) + 40 : NSMinX(screen) + 40,
                          NSMaxY(screen) - 40};
        [g_tray_item.menu popUpMenuPositioningItem:nil atLocation:corner inView:nil];
        [timer invalidate];
        NSApp.appearance = before;
        NSBitmapImageRep *menu = g_tray.menuDrawn, *button = g_tray.buttonDrawn;
        g_tray.menuDrawn = g_tray.buttonDrawn = nil;
        if (!menu || !button) return NULL;

        // In points: a strip of the bar with the icon, and the menu under it.
        const CGFloat pad = 14, bar = 24, gap = 6, scale = 2;
        NSSize menu_size = menu.size, button_size = button.size;
        int w = (int)(menu_size.width + 2 * pad), h = (int)(bar + gap + menu_size.height + pad);
        int pixels_w = (int)(w * scale), pixels_h = (int)(h * scale);
        NSBitmapImageRep *out =
            [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                    pixelsWide:pixels_w
                                                    pixelsHigh:pixels_h
                                                 bitsPerSample:8
                                               samplesPerPixel:4
                                                      hasAlpha:YES
                                                      isPlanar:NO
                                                colorSpaceName:NSCalibratedRGBColorSpace
                                                   bytesPerRow:pixels_w * 4
                                                  bitsPerPixel:32];
        if (!out) return NULL;
        out.size = NSMakeSize(w, h);
        NSGraphicsContext *context = [NSGraphicsContext graphicsContextWithBitmapImageRep:out];
        [NSGraphicsContext saveGraphicsState];
        [NSGraphicsContext setCurrentContext:context];
        [[NSColor colorWithWhite:0.09 alpha:1] setFill];
        NSRectFill(NSMakeRect(0, 0, w, h));
        [[NSColor colorWithWhite:0.16 alpha:1] setFill];
        NSRectFill(NSMakeRect(0, h - bar, w, bar));
        draw_pixels(button, NSMakeRect(pad, h - bar + (bar - button_size.height) / 2,
                                       button_size.width, button_size.height));
        NSRect panel = NSMakeRect(pad, pad, menu_size.width, menu_size.height);
        [[NSColor colorWithWhite:0.20 alpha:1] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:panel xRadius:10 yRadius:10] fill];
        draw_pixels(menu, panel);
        [context flushGraphics];
        [NSGraphicsContext restoreGraphicsState];

        // The ground is opaque, so the premultiplied pixels are the colors themselves.
        usize size = (usize)pixels_w * (usize)pixels_h * 4;
        u8 *rgba = malloc(size);
        if (!rgba) return NULL;
        memcpy(rgba, out.bitmapData, size);
        *width = pixels_w;
        *height = pixels_h;
        return rgba;
    }
}

// The Dock icon's menu: New Window above the list of windows the system adds by itself.
static NSMenu *dock_menu(id self, SEL cmd, NSApplication *sender) {
    (void)self, (void)cmd, (void)sender;
    if (!g_target) g_target = [WyeMenuTarget new];
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:@"New Window"
                                                  action:@selector(fire:)
                                           keyEquivalent:@""];
    item.target = g_target;
    item.representedObject = @"new-window";
    [menu addItem:item];
    return menu;
}

// A click on the Dock icon while no window is open opens one. With a window minimized the
// system brings that one back, which is what saying yes asks of it.
static BOOL dock_reopen(id self, SEL cmd, NSApplication *sender, BOOL visible) {
    (void)self, (void)cmd;
    if (visible) return YES;
    for (NSWindow *w in sender.windows)
        if (w.isMiniaturized) return YES;
    window_post_action("new-window");
    return NO;
}

void cocoa_install_dock(void) {
    // SDL owns the application's delegate: the two answers are added to its class. One it
    // already gives is left alone.
    Class delegate = [[NSApp delegate] class];
    if (!delegate) return;
    class_addMethod(delegate, @selector(applicationDockMenu:), (IMP)dock_menu, "@@:@");
    class_addMethod(delegate, @selector(applicationShouldHandleReopen:hasVisibleWindows:),
                    (IMP)dock_reopen, "c@:@c");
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

// A document opened from bytes that stay the caller's; NULL when it is not a PDF, or is locked
// by a password other than the empty one.
static CGPDFDocumentRef pdf_open(const void *data, usize len) {
    CFDataRef bytes = CFDataCreateWithBytesNoCopy(NULL, data, (CFIndex)len, kCFAllocatorNull);
    CGDataProviderRef provider = bytes ? CGDataProviderCreateWithCFData(bytes) : NULL;
    CGPDFDocumentRef doc = provider ? CGPDFDocumentCreateWithProvider(provider) : NULL;
    if (provider) CGDataProviderRelease(provider);
    if (bytes) CFRelease(bytes);
    if (doc && !CGPDFDocumentIsUnlocked(doc) && !CGPDFDocumentUnlockWithPassword(doc, "")) {
        CGPDFDocumentRelease(doc);
        doc = NULL;
    }
    return doc;
}

// Quarter turns clockwise, as the page asks to be shown.
static int pdf_turns(CGPDFPageRef page) {
    int angle = CGPDFPageGetRotationAngle(page) % 360;
    return (angle < 0 ? angle + 360 : angle) / 90;
}

static CGRect pdf_box(CGPDFPageRef page) {
    CGRect box = CGRectStandardize(CGPDFPageGetBoxRect(page, kCGPDFCropBox));
    if (box.size.width < 1 || box.size.height < 1)
        box = CGRectStandardize(CGPDFPageGetBoxRect(page, kCGPDFMediaBox));
    return box;
}

f32 *cocoa_pdf_pages(const void *data, usize len, u32 *count) {
    *count = 0;
    @autoreleasepool {
        CGPDFDocumentRef doc = pdf_open(data, len);
        size_t n = doc ? CGPDFDocumentGetNumberOfPages(doc) : 0;
        f32 *sizes = n && n <= PLATFORM_PDF_MAX_PAGES ? malloc(n * 2 * sizeof *sizes) : NULL;
        for (size_t i = 0; sizes && i < n; i++) {
            CGPDFPageRef page = CGPDFDocumentGetPage(doc, i + 1);
            CGRect box = page ? pdf_box(page) : CGRectZero;
            bool sideways = page && pdf_turns(page) % 2;
            // Nonsense sizes become a sheet of paper rather than a picture of no pixels.
            f32 w = (f32)box.size.width, h = (f32)box.size.height;
            if (!(w >= 1 && w <= 14400 && h >= 1 && h <= 14400)) w = 612, h = 792;
            sizes[2 * i] = sideways ? h : w;
            sizes[2 * i + 1] = sideways ? w : h;
        }
        if (doc) CGPDFDocumentRelease(doc);
        if (sizes) *count = (u32)n;
        return sizes;
    }
}

u8 *cocoa_pdf_render(const void *data, usize len, u32 index, int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return NULL;
    @autoreleasepool {
        CGPDFDocumentRef doc = pdf_open(data, len);
        CGPDFPageRef page = doc && index < CGPDFDocumentGetNumberOfPages(doc)
                                ? CGPDFDocumentGetPage(doc, index + 1)
                                : NULL;
        u8 *out = page ? calloc((size_t)width * (size_t)height, 4) : NULL;
        CGColorSpaceRef space = out ? CGColorSpaceCreateWithName(kCGColorSpaceSRGB) : NULL;
        CGContextRef ctx =
            space ? CGBitmapContextCreate(
                        out, (size_t)width, (size_t)height, 8, (size_t)width * 4, space,
                        (CGBitmapInfo)kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big)
                  : NULL;
        if (ctx) {
            CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
            CGContextFillRect(ctx, CGRectMake(0, 0, width, height));
            CGRect box = pdf_box(page);
            CGFloat x0 = box.origin.x, y0 = box.origin.y, w = box.size.width, h = box.size.height;
            int turns = pdf_turns(page);
            CGFloat shown_w = turns % 2 ? h : w, shown_h = turns % 2 ? w : h;
            CGContextScaleCTM(ctx, width / shown_w, height / shown_h);
            // The crop box, turned clockwise, onto (0, 0, shown_w, shown_h); y points up.
            CGAffineTransform turn[4] = {
                {1, 0, 0, 1, -x0, -y0},
                {0, -1, 1, 0, -y0, x0 + w},
                {-1, 0, 0, -1, x0 + w, y0 + h},
                {0, 1, -1, 0, y0 + h, -x0},
            };
            CGContextConcatCTM(ctx, turn[turns]);
            CGContextClipToRect(ctx, box);
            CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
            CGContextDrawPDFPage(ctx, page);
            CGContextRelease(ctx);
        } else {
            free(out);
            out = NULL;
        }
        if (space) CGColorSpaceRelease(space);
        if (doc) CGPDFDocumentRelease(doc);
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
                                  // An error is not the person's choice but a bundle macOS
                                  // will not take (unsigned, or signed without its
                                  // Info.plist); said once, in the system log and on stderr.
                                  static dispatch_once_t once;
                                  if (error)
                                      dispatch_once(&once, ^{
                                          NSLog(@"wye: no system notifications: %@",
                                                error.localizedDescription);
                                      });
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

u8 *cocoa_clipboard_image(usize *len) {
    @autoreleasepool {
        *len = 0;
        NSPasteboard *board = [NSPasteboard generalPasteboard];
        if ([board canReadObjectForClasses:@[ [NSURL class] ]
                                   options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}])
            return NULL;
        NSData *data = [board dataForType:NSPasteboardTypePNG];
        if (!data) {
            // Preview, Safari and others copy a TIFF only.
            NSData *tiff = [board dataForType:NSPasteboardTypeTIFF];
            NSBitmapImageRep *rep = tiff ? [NSBitmapImageRep imageRepWithData:tiff] : nil;
            data = rep ? [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                       : nil;
        }
        if (!data.length) return NULL;
        u8 *out = malloc(data.length);
        ASSERT(out);
        memcpy(out, data.bytes, data.length);
        *len = data.length;
        return out;
    }
}

void cocoa_beep(void) {
    NSBeep();
}

void cocoa_set_badge(u32 count) {
    @autoreleasepool {
        NSString *label = count ? [NSString stringWithFormat:@"%u", count] : nil;
        [[NSApp dockTile] setBadgeLabel:label];
    }
}

// One of the system's own pointers that AppKit does not name, loaded as SDL loads it for
// SDL_CreateSystemCursor, or the public one that looks most like it.
static NSCursor *hidden_cursor(NSString *name, NSCursor *fallback) {
    NSString *dir = [@"/System/Library/Frameworks/ApplicationServices.framework/Versions/A/"
                     @"Frameworks/HIServices.framework/Versions/A/Resources/cursors"
        stringByAppendingPathComponent:name];
    NSDictionary *info = [NSDictionary
        dictionaryWithContentsOfFile:[dir stringByAppendingPathComponent:@"info.plist"]];
    NSImage *image =
        [[NSImage alloc] initWithContentsOfFile:[dir stringByAppendingPathComponent:@"cursor.pdf"]];
    if (!info || !image || !image.isValid || [[info valueForKey:@"frames"] integerValue] > 1)
        return fallback;
    NSPoint hot = NSMakePoint([[info valueForKey:@"hotx"] doubleValue],
                              [[info valueForKey:@"hoty"] doubleValue]);
    return [[NSCursor alloc] initWithImage:image hotSpot:hot];
}

void cocoa_set_cursor(MouseCursor cursor) {
    static NSCursor *shapes[MOUSE_CURSOR_COUNT];
    if (cursor >= MOUSE_CURSOR_COUNT) return;
    @autoreleasepool {
        if (!shapes[cursor]) {
            switch (cursor) {
            case MOUSE_RESIZE_COLUMNS:
                shapes[cursor] = hidden_cursor(@"resizeeastwest", [NSCursor resizeLeftRightCursor]);
                break;
            case MOUSE_RESIZE_ROWS:
                shapes[cursor] = hidden_cursor(@"resizenorthsouth", [NSCursor resizeUpDownCursor]);
                break;
            default:
                shapes[cursor] = [NSCursor arrowCursor];
            }
        }
        if ([NSCursor currentCursor] != shapes[cursor]) [shapes[cursor] set];
    }
}

// Whether an event falls on the band of the title bar, past its buttons.
static bool in_titlebar(NSWindow *w, NSEvent *event) {
    if (!(w.styleMask & NSWindowStyleMaskFullSizeContentView) ||
        (w.styleMask & NSWindowStyleMaskFullScreen))
        return false;
    NSPoint at = event.locationInWindow;
    NSButton *zoom = [w standardWindowButton:NSWindowZoomButton];
    return at.y > NSMaxY(w.contentLayoutRect) && at.y <= NSHeight(w.frame) &&
           (!zoom || at.x > NSMaxX(zoom.frame));
}

// What a double click on a title bar does, as chosen in System Settings > Desktop & Dock:
// zoom ("Maximize", "Fill", or nothing chosen), minimize, or nothing.
static void titlebar_double_click(NSWindow *w) {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    NSString *action = [defaults stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"None"]) return;
    if ([action isEqualToString:@"Minimize"] ||
        (!action && [defaults boolForKey:@"AppleMiniaturizeOnDoubleClick"]))
        [w performMiniaturize:nil];
    else
        [w performZoom:nil];
}

static id g_titlebar_monitor;

void cocoa_unify_titlebar(void *nswindow) {
    @autoreleasepool {
        NSWindow *w = (__bridge NSWindow *)nswindow;
        w.styleMask |= NSWindowStyleMaskFullSizeContentView;
        w.titlebarAppearsTransparent = YES;
        // The title stays set, for the Window menu and Mission Control, but the application
        // draws its own.
        w.titleVisibility = NSWindowTitleHidden;
        // With the content under the title bar, the clicks there reach SDL's view and the
        // system no longer zooms on a double click: it is done here, and the click goes no
        // further, so that it is never done twice.
        if (g_titlebar_monitor) return;
        g_titlebar_monitor = [NSEvent
            addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown
                                         handler:^NSEvent *(NSEvent *event) {
                                             NSWindow *on = event.window;
                                             if (event.clickCount != 2 || !on ||
                                                 !in_titlebar(on, event))
                                                 return event;
                                             titlebar_double_click(on);
                                             return nil;
                                         }];
    }
}

float cocoa_titlebar_height(void *nswindow, float *buttons_end) {
    @autoreleasepool {
        NSWindow *w = (__bridge NSWindow *)nswindow;
        if (buttons_end) *buttons_end = 0;
        if (!(w.styleMask & NSWindowStyleMaskFullSizeContentView) ||
            (w.styleMask & NSWindowStyleMaskFullScreen))
            return 0;
        // contentLayoutRect is the part of the content no bar covers.
        CGFloat h = NSHeight(w.frame) - NSHeight(w.contentLayoutRect);
        NSButton *zoom = [w standardWindowButton:NSWindowZoomButton];
        if (buttons_end && zoom) *buttons_end = (float)NSMaxX(zoom.frame);
        return h > 0 ? (float)h : 0;
    }
}
