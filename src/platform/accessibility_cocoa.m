// What VoiceOver is told about a window: the tree a frame published (a11y/a11y.h) turned into
// NSAccessibility elements. SDL's content view is the parent of them all. Its class is
// replaced, for that one view, by a subclass made at run time that answers the accessibility
// questions (children, focus, hit test) from the tree, so that SDL's own code is untouched.
//
// An element is kept per node id for as long as the node exists, because VoiceOver holds on to
// the element it is reading. Text nodes answer the text protocol from the rope the tree
// cloned. What VoiceOver asks to be done is posted to the main loop as an EV_A11Y event, and
// carried out there as a key or a click would.
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

// Foundation has its own MIN and MAX; Wye's are the same.
#undef MIN
#undef MAX
#include "platform/accessibility.h"
#include "platform/window_internal.h"

@class WyeA11yBridge;

@interface WyeA11yElement : NSAccessibilityElement
@property(weak) WyeA11yBridge *bridge;
@property u64 nodeId;
@property NSMutableArray<WyeA11yElement *> *kids;
@end

@interface WyeA11yBridge : NSObject
@property(weak) NSWindow *window;
@property(weak) NSView *view;
@property Window *wye;
@property const A11yTree *tree;
@property NSMutableDictionary<NSNumber *, WyeA11yElement *> *elements;
@property NSMutableArray<WyeA11yElement *> *roots;
- (const A11yNode *)node:(u64)nodeId;
- (WyeA11yElement *)element:(u64)nodeId;
- (NSRect)screenRect:(A11yRect)r;
- (NSPoint)pointInTree:(NSPoint)screen;
@end

static char k_bridge_key;

static WyeA11yBridge *bridge_of_view(id view) {
    return objc_getAssociatedObject(view, &k_bridge_key);
}

static NSString *ns(Str s) {
    if (!s.len) return @"";
    NSString *out = [[NSString alloc] initWithBytes:s.ptr length:s.len encoding:NSUTF8StringEncoding];
    return out ? out : @"";
}

static NSAccessibilityRole role_of(u8 role) {
    switch (role) {
    case A11Y_WINDOW:
    case A11Y_GROUP:
    case A11Y_DIALOG:
        return NSAccessibilityGroupRole;
    case A11Y_BUTTON:
        return NSAccessibilityButtonRole;
    case A11Y_CHECKBOX:
        return NSAccessibilityCheckBoxRole;
    case A11Y_TEXT_FIELD:
        return NSAccessibilityTextFieldRole;
    case A11Y_TEXT_AREA:
        return NSAccessibilityTextAreaRole;
    case A11Y_LIST:
        return NSAccessibilityListRole;
    case A11Y_TREE:
        return NSAccessibilityOutlineRole;
    case A11Y_LIST_ITEM:
    case A11Y_TREE_ITEM:
    case A11Y_ROW:
        return NSAccessibilityRowRole;
    case A11Y_TAB:
        return NSAccessibilityRadioButtonRole;
    case A11Y_TAB_LIST:
        return NSAccessibilityTabGroupRole;
    case A11Y_TABLE:
        return NSAccessibilityTableRole;
    case A11Y_CELL:
        return NSAccessibilityCellRole;
    case A11Y_MENU:
        return NSAccessibilityMenuRole;
    case A11Y_MENU_ITEM:
        return NSAccessibilityMenuItemRole;
    case A11Y_IMAGE:
        return NSAccessibilityImageRole;
    default:
        return NSAccessibilityStaticTextRole;
    }
}

@implementation WyeA11yElement

- (const A11yNode *)n {
    return [self.bridge node:self.nodeId];
}

- (const A11yText *)t {
    const A11yNode *n = [self n];
    const A11yTree *tree = self.bridge.tree;
    if (!n || !tree || n->text < 0 || (usize)n->text >= tree->texts.len) return NULL;
    return &tree->texts.items[n->text];
}

- (void)post:(A11yRequestKind)kind start:(u32)start len:(u32)len value:(NSString *)value {
    if (!self.bridge.wye) return;
    window_post_a11y(self.bridge.wye, (u8)kind, self.nodeId, start, len,
                     value ? value.UTF8String : NULL);
}

- (BOOL)isAccessibilityElement {
    const A11yNode *n = [self n];
    return n && n->role != A11Y_GROUP && n->role != A11Y_WINDOW;
}

- (NSAccessibilityRole)accessibilityRole {
    const A11yNode *n = [self n];
    return n ? role_of(n->role) : NSAccessibilityUnknownRole;
}

- (NSAccessibilitySubrole)accessibilitySubrole {
    const A11yNode *n = [self n];
    if (n && n->role == A11Y_DIALOG) return NSAccessibilityDialogSubrole;
    if (n && n->role == A11Y_TREE_ITEM) return NSAccessibilityOutlineRowSubrole;
    return nil;
}

- (NSString *)accessibilityLabel {
    const A11yNode *n = [self n];
    return n ? ns(n->label) : @"";
}

- (NSString *)accessibilityHelp {
    const A11yNode *n = [self n];
    if (!n) return nil;
    NSString *d = ns(n->description);
    if (n->shortcut.len) d = [NSString stringWithFormat:@"%@%@%@", d, d.length ? @", " : @"", ns(n->shortcut)];
    return d.length ? d : nil;
}

- (id)accessibilityValue {
    const A11yNode *n = [self n];
    if (!n) return nil;
    const A11yText *t = [self t];
    if (t) {
        ArenaMark m = scratch_begin(NULL);
        NSString *v = ns(a11y_text_value(t, m.arena));
        scratch_end(m);
        return v;
    }
    if (n->role == A11Y_CHECKBOX) return @((n->state & A11Y_MIXED) ? 2 : (n->state & A11Y_CHECKED) ? 1 : 0);
    if (n->value.len) return ns(n->value);
    if (n->count) return [NSString stringWithFormat:@"%u of %u", n->index, n->count];
    return nil;
}

- (void)setAccessibilityValue:(id)value {
    if ([value isKindOfClass:[NSString class]])
        [self post:A11Y_REQ_SET_VALUE start:0 len:0 value:value];
}

- (NSRect)accessibilityFrame {
    const A11yNode *n = [self n];
    return n ? [self.bridge screenRect:n->rect] : NSZeroRect;
}

- (id)accessibilityParent {
    const A11yNode *n = [self n];
    if (n && n->parent) {
        WyeA11yElement *p = [self.bridge element:n->parent];
        if (p) return p;
    }
    return self.bridge.view;
}

- (NSArray *)accessibilityChildren {
    return self.kids;
}

- (BOOL)isAccessibilityFocused {
    return self.bridge.tree && self.bridge.tree->focus == self.nodeId;
}

- (void)setAccessibilityFocused:(BOOL)focused {
    if (focused) [self post:A11Y_REQ_FOCUS start:0 len:0 value:nil];
}

- (BOOL)isAccessibilityEnabled {
    const A11yNode *n = [self n];
    return n && !(n->state & A11Y_DISABLED);
}

- (BOOL)isAccessibilitySelected {
    const A11yNode *n = [self n];
    return n && (n->state & A11Y_SELECTED);
}

- (BOOL)isAccessibilityExpanded {
    const A11yNode *n = [self n];
    return n && (n->state & A11Y_EXPANDED);
}

- (BOOL)isAccessibilityDisclosed {
    const A11yNode *n = [self n];
    return n && (n->state & A11Y_EXPANDED);
}

- (NSInteger)accessibilityDisclosureLevel {
    const A11yNode *n = [self n];
    return n && n->level ? (NSInteger)n->level - 1 : 0;
}

- (NSInteger)accessibilityIndex {
    const A11yNode *n = [self n];
    return n && n->index ? (NSInteger)n->index - 1 : 0;
}

- (BOOL)accessibilityPerformPress {
    [self post:A11Y_REQ_PRESS start:0 len:0 value:nil];
    return YES;
}

- (BOOL)accessibilityPerformShowMenu {
    [self post:A11Y_REQ_SHOW_MENU start:0 len:0 value:nil];
    return YES;
}

- (BOOL)accessibilityPerformPick {
    return [self accessibilityPerformPress];
}

- (void)accessibilityScrollToVisible {
    [self post:A11Y_REQ_SCROLL_TO start:0 len:0 value:nil];
}

- (BOOL)isAccessibilitySelectorAllowed:(SEL)selector {
    const A11yNode *n = [self n];
    if (!n) return NO;
    if (selector == @selector(accessibilityPerformPress) ||
        selector == @selector(accessibilityPerformPick))
        return (n->actions & A11Y_PRESS) != 0;
    if (selector == @selector(accessibilityPerformShowMenu))
        return (n->actions & A11Y_SHOW_MENU) != 0;
    if (selector == @selector(setAccessibilityFocused:)) return (n->actions & A11Y_FOCUS) != 0;
    if (selector == @selector(setAccessibilitySelectedTextRange:))
        return (n->actions & A11Y_SET_SELECTION) != 0;
    if (selector == @selector(setAccessibilityValue:)) return (n->actions & A11Y_SET_VALUE) != 0;
    return [super isAccessibilitySelectorAllowed:selector];
}

// --- the text protocol: UTF-16 units, as NSString counts -------------------------------------

- (NSInteger)accessibilityNumberOfCharacters {
    const A11yText *t = [self t];
    return t ? a11y_text_length(t, A11Y_UTF16) : 0;
}

- (NSRange)accessibilitySelectedTextRange {
    const A11yText *t = [self t];
    if (!t) return NSMakeRange(0, 0);
    u32 start, len;
    a11y_text_selection(t, A11Y_UTF16, &start, &len);
    return NSMakeRange(start, len);
}

- (NSArray<NSValue *> *)accessibilitySelectedTextRanges {
    return @[ [NSValue valueWithRange:[self accessibilitySelectedTextRange]] ];
}

- (void)setAccessibilitySelectedTextRange:(NSRange)range {
    [self post:A11Y_REQ_SET_SELECTION
         start:(u32)MIN(range.location, UINT32_MAX)
           len:(u32)MIN(range.length, UINT32_MAX)
         value:nil];
}

- (NSString *)accessibilitySelectedText {
    NSRange r = [self accessibilitySelectedTextRange];
    return [self accessibilityStringForRange:r];
}

- (NSRange)accessibilityVisibleCharacterRange {
    const A11yText *t = [self t];
    if (!t || !t->spot_count) return NSMakeRange(0, 0);
    u32 a, alen, b, blen;
    a11y_text_line_range(t, A11Y_UTF16, t->spots[0].line, &a, &alen);
    a11y_text_line_range(t, A11Y_UTF16, t->spots[t->spot_count - 1].line, &b, &blen);
    return NSMakeRange(a, b + blen - a);
}

- (NSInteger)accessibilityInsertionPointLineNumber {
    const A11yText *t = [self t];
    if (!t) return 0;
    return a11y_text_line_of(t, A11Y_UTF16, a11y_text_to_units(t, A11Y_UTF16, t->head));
}

- (NSInteger)accessibilityLineForIndex:(NSInteger)index {
    const A11yText *t = [self t];
    return t ? a11y_text_line_of(t, A11Y_UTF16, (u32)CLAMP(index, 0, UINT32_MAX)) : 0;
}

- (NSRange)accessibilityRangeForLine:(NSInteger)line {
    const A11yText *t = [self t];
    if (!t) return NSMakeRange(0, 0);
    u32 start, len;
    a11y_text_line_range(t, A11Y_UTF16, (u32)CLAMP(line, 0, UINT32_MAX), &start, &len);
    return NSMakeRange(start, len);
}

- (NSString *)accessibilityStringForRange:(NSRange)range {
    const A11yText *t = [self t];
    if (!t) return @"";
    ArenaMark m = scratch_begin(NULL);
    NSString *s = ns(a11y_text_range(t, A11Y_UTF16, (u32)MIN(range.location, UINT32_MAX),
                                     (u32)MIN(range.length, UINT32_MAX), m.arena));
    scratch_end(m);
    return s;
}

- (NSAttributedString *)accessibilityAttributedStringForRange:(NSRange)range {
    return [[NSAttributedString alloc] initWithString:[self accessibilityStringForRange:range]];
}

- (NSRange)accessibilityRangeForIndex:(NSInteger)index {
    const A11yText *t = [self t];
    if (!t) return NSMakeRange(0, 0);
    u32 i = (u32)CLAMP(index, 0, UINT32_MAX);
    u32 at = a11y_text_to_units(t, A11Y_UTF16, a11y_text_to_bytes(t, A11Y_UTF16, i));
    u32 next = a11y_text_to_units(
        t, A11Y_UTF16, rope_clip(&t->rope, a11y_text_to_bytes(t, A11Y_UTF16, at) + 1, true));
    return NSMakeRange(at, next > at ? next - at : 0);
}

- (NSRange)accessibilityStyleRangeForIndex:(NSInteger)index {
    return [self accessibilityRangeForLine:[self accessibilityLineForIndex:index]];
}

- (NSRect)accessibilityFrameForRange:(NSRange)range {
    const A11yText *t = [self t];
    if (!t) return NSZeroRect;
    A11yRect r = a11y_text_range_rect(t, A11Y_UTF16, (u32)MIN(range.location, UINT32_MAX),
                                      (u32)MIN(range.length, UINT32_MAX));
    if (r.w <= 0 && r.h <= 0) return NSZeroRect;
    return [self.bridge screenRect:r];
}

- (NSRange)accessibilityRangeForPosition:(NSPoint)point {
    const A11yText *t = [self t];
    if (!t) return NSMakeRange(0, 0);
    NSPoint p = [self.bridge pointInTree:point];
    u32 i = a11y_text_index_at(t, A11Y_UTF16, (f32)p.x, (f32)p.y);
    return [self accessibilityRangeForIndex:i];
}

@end

@implementation WyeA11yBridge

- (const A11yNode *)node:(u64)nodeId {
    return self.tree ? a11y_find(self.tree, nodeId) : NULL;
}

- (WyeA11yElement *)element:(u64)nodeId {
    return self.elements[@(nodeId)];
}

- (NSRect)screenRect:(A11yRect)r {
    NSView *view = self.view;
    if (!view || !view.window) return NSZeroRect;
    CGFloat y = view.isFlipped ? r.y : view.bounds.size.height - r.y - r.h;
    NSRect inView = NSMakeRect(r.x, y, r.w, r.h);
    return [view.window convertRectToScreen:[view convertRect:inView toView:nil]];
}

- (NSPoint)pointInTree:(NSPoint)screen {
    NSView *view = self.view;
    if (!view || !view.window) return NSZeroPoint;
    NSRect inWindow = [view.window convertRectFromScreen:NSMakeRect(screen.x, screen.y, 0, 0)];
    NSPoint p = [view convertPoint:inWindow.origin fromView:nil];
    if (!view.isFlipped) p.y = view.bounds.size.height - p.y;
    return p;
}

@end

// --- the content view's answers --------------------------------------------------------------

static NSArray *view_children(id self, SEL cmd) {
    (void)cmd;
    WyeA11yBridge *b = bridge_of_view(self);
    return b && b.tree ? b.roots : @[];
}

static id view_focused(id self, SEL cmd) {
    (void)cmd;
    WyeA11yBridge *b = bridge_of_view(self);
    WyeA11yElement *e = b && b.tree ? [b element:b.tree->focus] : nil;
    return e ? e : self;
}

static id view_hit(id self, SEL cmd, NSPoint point) {
    (void)cmd;
    WyeA11yBridge *b = bridge_of_view(self);
    if (!b || !b.tree) return self;
    NSPoint p = [b pointInTree:point];
    const A11yNode *n = a11y_hit(b.tree, (f32)p.x, (f32)p.y);
    // A group is no element of its own: the nearest ancestor that is, or the view.
    while (n && (n->role == A11Y_GROUP || n->role == A11Y_WINDOW) && n->parent)
        n = a11y_find(b.tree, n->parent);
    WyeA11yElement *e = n ? [b element:n->id] : nil;
    return e ? e : self;
}

static BOOL view_is_element(id self, SEL cmd) {
    (void)self, (void)cmd;
    return NO;
}

// Gives SDL's content view, this one only, a class that answers from the bridge.
static void adopt_view(NSView *view) {
    Class base = object_getClass(view);
    NSString *name = [NSString stringWithFormat:@"WyeAccessible_%s", class_getName(base)];
    if ([NSStringFromClass(base) hasPrefix:@"WyeAccessible_"]) return;
    Class sub = NSClassFromString(name);
    if (!sub) {
        sub = objc_allocateClassPair(base, name.UTF8String, 0);
        if (!sub) return;
        class_addMethod(sub, @selector(accessibilityChildren), (IMP)view_children, "@@:");
        class_addMethod(sub, @selector(accessibilityFocusedUIElement), (IMP)view_focused, "@@:");
        class_addMethod(sub, @selector(accessibilityHitTest:), (IMP)view_hit, "@@:{CGPoint=dd}");
        class_addMethod(sub, @selector(isAccessibilityElement), (IMP)view_is_element, "c@:");
        objc_registerClassPair(sub);
    }
    object_setClass(view, sub);
}

static WyeA11yBridge *bridge_for(Window *w, bool make) {
    NSWindow *window = (__bridge NSWindow *)window_native(w);
    if (!window) return nil;
    NSView *view = window.contentView;
    if (!view) return nil;
    WyeA11yBridge *b = bridge_of_view(view);
    if (b || !make) return b;
    b = [WyeA11yBridge new];
    b.window = window;
    b.view = view;
    b.wye = w;
    b.elements = [NSMutableDictionary new];
    b.roots = [NSMutableArray new];
    objc_setAssociatedObject(view, &k_bridge_key, b, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    adopt_view(view);
    return b;
}

// --- the interface --------------------------------------------------------------------------

bool platform_screen_reader(void) {
    // Asked every frame: the answer is read again at most every half second.
    static f64 asked_at;
    static bool on;
    f64 now = [NSDate timeIntervalSinceReferenceDate];
    if (now - asked_at > 0.5) {
        asked_at = now;
        on = [[NSWorkspace sharedWorkspace] isVoiceOverEnabled];
    }
    return on;
}

void platform_a11y_shutdown(void) {
}

A11yUnits platform_a11y_units(void) {
    return A11Y_UTF16;
}

static void post(id element, NSAccessibilityNotificationName name) {
    if (element) NSAccessibilityPostNotification(element, name);
}

void window_a11y_publish(Window *w, const A11yTree *tree, const A11yEvent *events, u32 count) {
    WyeA11yBridge *b = bridge_for(w, tree != NULL);
    if (!b) return;
    b.tree = tree;
    if (!tree) {
        [b.elements removeAllObjects];
        [b.roots removeAllObjects];
        return;
    }
    // The elements of the nodes that are gone, before anything is said about the others.
    bool layout = false;
    for (u32 i = 0; i < count; i++) {
        if (events[i].kind != A11Y_EV_REMOVED) continue;
        WyeA11yElement *e = [b element:events[i].id];
        if (e) post(e, NSAccessibilityUIElementDestroyedNotification);
        [b.elements removeObjectForKey:@(events[i].id)];
        layout = true;
    }
    // Every node has its element, and every element its children, in the order of the tree.
    [b.roots removeAllObjects];
    for (usize i = 0; i < tree->nodes.len; i++) {
        const A11yNode *n = &tree->nodes.items[i];
        WyeA11yElement *e = [b element:n->id];
        if (!e) {
            e = [WyeA11yElement new];
            e.bridge = b;
            e.nodeId = n->id;
            b.elements[@(n->id)] = e;
        }
        e.kids = [NSMutableArray new];
    }
    for (usize i = 0; i < tree->nodes.len; i++) {
        const A11yNode *n = &tree->nodes.items[i];
        WyeA11yElement *e = [b element:n->id];
        WyeA11yElement *parent = n->parent ? [b element:n->parent] : nil;
        [(parent ? parent.kids : b.roots) addObject:e];
    }
    for (u32 i = 0; i < count; i++) {
        const A11yEvent *ev = &events[i];
        WyeA11yElement *e = [b element:ev->id];
        switch (ev->kind) {
        case A11Y_EV_ADDED:
            layout = true;
            break;
        case A11Y_EV_CHANGED:
            if (ev->changes & (A11Y_CH_VALUE | A11Y_CH_TEXT))
                post(e, NSAccessibilityValueChangedNotification);
            if (ev->changes & A11Y_CH_LABEL) post(e, NSAccessibilityTitleChangedNotification);
            if (ev->changes & A11Y_CH_SELECTION)
                post(e, NSAccessibilitySelectedTextChangedNotification);
            if ((ev->changes & A11Y_CH_STATE) && ev->node && ev->node->parent &&
                (ev->node->state & A11Y_SELECTED))
                post([b element:ev->node->parent], NSAccessibilitySelectedChildrenChangedNotification);
            if (ev->changes & (A11Y_CH_RECT | A11Y_CH_PLACE)) layout = true;
            break;
        case A11Y_EV_FOCUS:
            post(e ? (id)e : (id)b.view, NSAccessibilityFocusedUIElementChangedNotification);
            break;
        default:
            break;
        }
    }
    if (layout) post(b.view, NSAccessibilityLayoutChangedNotification);
}

void window_a11y_announce(Window *w, Str text) {
    NSWindow *window = (__bridge NSWindow *)window_native(w);
    if (!window || !text.len) return;
    NSAccessibilityPostNotificationWithUserInfo(
        window, NSAccessibilityAnnouncementRequestedNotification, @{
            NSAccessibilityAnnouncementKey : ns(text),
            NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)
        });
}
