#import <Cocoa/Cocoa.h>

#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include "mac_journal.h"
#include "game/game.h"
#include <cstring>

namespace {
NSColor *journalColor(unsigned rgb) {
    return [NSColor colorWithSRGBRed:((rgb >> 16) & 255) / 255.0
                               green:((rgb >> 8) & 255) / 255.0 blue:(rgb & 255) / 255.0 alpha:1];
}
NSColor *paper() { return journalColor(0xFAF4E4); }
NSColor *pine() { return journalColor(0x375A43); }
NSColor *ink() { return journalColor(0x2B392F); }
NSColor *mutedInk() { return journalColor(0x586150); }
NSColor *rim() { return journalColor(0xCCBFA2); }

void drawRounded(NSRect rect, CGFloat radius, NSColor *fill, NSColor *stroke) {
    NSBezierPath *shape = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(rect, .5, .5)
                                                         xRadius:radius yRadius:radius];
    [fill setFill];
    [shape fill];
    [stroke setStroke];
    shape.lineWidth = 1;
    [shape stroke];
}
}  // namespace

@interface HHJournalView : NSView
@end
@implementation HHJournalView
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)dirty { [paper() setFill]; NSRectFill(dirty); }
@end

@interface HHTitleView : HHJournalView
@end
@implementation HHTitleView
- (void)drawRect:(NSRect)dirty {
    NSGradient *sky = [[NSGradient alloc] initWithStartingColor:journalColor(0x21494C)
                                                   endingColor:journalColor(0x171E2B)];
    [sky drawInRect:self.bounds angle:70];
    NSBezierPath *trim = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 8, 8) xRadius:13 yRadius:13];
    [journalColor(0xBCAA78) setStroke];
    [trim stroke];
}
@end

@interface HHJournalBanner : HHJournalView
@end
@implementation HHJournalBanner
- (void)drawRect:(NSRect)dirty {
    NSGradient *cloth = [[NSGradient alloc] initWithStartingColor:journalColor(0x25473C)
                                                     endingColor:journalColor(0x385F50)];
    [cloth drawInRect:self.bounds angle:10];
    [journalColor(0xCFB377) setFill];
    NSRectFill(NSMakeRect(0, 5, NSWidth(self.bounds), 1));
    NSRectFill(NSMakeRect(0, NSHeight(self.bounds) - 5, NSWidth(self.bounds), 1));
}
@end

@interface HHJournalCard : NSView
@end
@implementation HHJournalCard
- (NSView *)hitTest:(NSPoint)point { return nil; }
- (void)drawRect:(NSRect)dirty {
    drawRounded(self.bounds, 10, journalColor(0xFFFAEE), journalColor(0xDDD3BA));
}
@end

@interface HHJournalButton : NSButton
@end
@implementation HHJournalButton
- (void)drawRect:(NSRect)dirty {
    BOOL solid = self.enabled && (self.tag == JournalResume || self.state == NSControlStateValueOn);
    NSColor *fill = solid ? pine() : journalColor(0xE8ECDB);
    NSColor *border = solid ? pine() : journalColor(0xA4AF95);
    NSColor *text = solid ? paper() : pine();
    if (self.highlighted) fill = solid ? ink() : journalColor(0xD5DEC9);
    if (!self.enabled) { fill = journalColor(0xEEEBDD); border = rim(); text = mutedInk(); }
    NSRect bezel = NSInsetRect(self.bounds, 1.5, 1.5);
    drawRounded(bezel, 8, fill, border);
    NSMutableParagraphStyle *paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.alignment = NSTextAlignmentCenter;
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{ NSFontAttributeName : self.font, NSForegroundColorAttributeName : text,
                             NSParagraphStyleAttributeName : paragraph };
    CGFloat height = ceil([self.title sizeWithAttributes:attrs].height);
    [self.title drawInRect:NSMakeRect(5, floor((NSHeight(bezel) - height) / 2) + NSMinY(bezel),
                                      NSWidth(self.bounds) - 10, height) withAttributes:attrs];
}
- (NSRect)focusRingMaskBounds { return NSInsetRect(self.bounds, 1.5, 1.5); }
- (void)drawFocusRingMask {
    [[NSBezierPath bezierPathWithRoundedRect:self.focusRingMaskBounds xRadius:8 yRadius:8] fill];
}
- (BOOL)acceptsFirstResponder { return self.enabled; }
- (BOOL)canBecomeKeyView { return self.enabled && !self.hidden; }
- (BOOL)becomeFirstResponder {
    if (![super becomeFirstResponder]) return NO;
    [self scrollRectToVisible:self.bounds];
    return YES;
}
- (void)keyDown:(NSEvent *)event {
    if ([event.charactersIgnoringModifiers isEqualToString:@"\r"] ||
        [event.charactersIgnoringModifiers isEqualToString:@"\x03"]) {
        [self performClick:nil];
        return;
    }
    [super keyDown:event];
}
@end

@interface HHJournalActions : NSObject
@property(nonatomic) NSInteger pending;
@property(nonatomic) BOOL accepting;
@property(nonatomic, strong) NSMutableArray<NSButton *> *buttons;
- (void)queue:(NSInteger)action;
- (void)choose:(NSButton *)button;
@end
@implementation HHJournalActions
- (void)queue:(NSInteger)action {
    if (!self.accepting) return;
    self.accepting = NO;
    self.pending = action;
    for (NSButton *button in self.buttons) button.enabled = NO;
}
- (void)choose:(NSButton *)button { [self queue:button.tag]; }
@end

@interface HHJournalSheet : NSPanel
@property(nonatomic, weak) HHJournalActions *actions;
@end
@implementation HHJournalSheet
- (BOOL)canBecomeKeyWindow { return YES; }
- (void)cancelOperation:(id)sender { [self.actions queue:JournalBack]; }
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if ([event.charactersIgnoringModifiers isEqualToString:@"\x1b"]) {
        [self.actions queue:JournalBack];
        return YES;
    }
    return [super performKeyEquivalent:event];
}
@end

namespace {
NSString *label(const std::string& text) {
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

NSString *brandFile(NSString *name, NSString *ext) {
    NSString *path = [NSBundle.mainBundle pathForResource:name ofType:ext];
    if (path) return path;
    NSString *assets = NSProcessInfo.processInfo.environment[@"SANDBOX_ASSET_DIR"] ?: @"assets";
    return [[assets stringByAppendingPathComponent:@"mac"] stringByAppendingPathComponent:[name stringByAppendingPathExtension:ext]];
}

CGFloat addText(NSView *view, const std::string& value, CGFloat x, CGFloat y, CGFloat width,
                CGFloat size, NSFontWeight weight, NSColor *color) {
    if (value.empty()) return y;
    NSTextField *field = [NSTextField wrappingLabelWithString:label(value)];
    field.font = [NSFont systemFontOfSize:size weight:weight];
    field.textColor = color;
    field.preferredMaxLayoutWidth = width;
    CGFloat height = ceil([field.cell cellSizeForBounds:NSMakeRect(0, 0, width, 100000)].height);
    field.frame = NSMakeRect(x, y, width, height);
    [view addSubview:field];
    return NSMaxY(field.frame);
}

NSButton *buttonFor(HHJournalActions *actions, const JournalChoice& choice, CGFloat maxWidth) {
    NSButton *button = [HHJournalButton buttonWithTitle:label(choice.label) target:actions action:@selector(choose:)];
    button.tag = choice.action;
    button.enabled = choice.enabled;
    button.font = [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold];
    button.focusRingType = NSFocusRingTypeExterior;
    if (choice.selected) {
        [button setButtonType:NSButtonTypePushOnPushOff];
        button.state = NSControlStateValueOn;
    }
    [button sizeToFit];
    CGFloat width = MIN(maxWidth, MAX(70, NSWidth(button.frame) + 6));
    [button setFrameSize:NSMakeSize(width, 30)];
    button.toolTip = button.title;
    [actions.buttons addObject:button];
    return button;
}

NSImage *atlasPicture(const UiAtlas& atlas, const char *key) {
    const UiAtlas::Sprite *s = atlas.sprite(key);
    if (!s || !s->w || !s->h || atlas.rgba.empty()) return nil;
    static NSMutableDictionary<NSString *, NSImage *> *pictures = [NSMutableDictionary dictionary];
    NSString *name = [NSString stringWithUTF8String:key];
    if (pictures[name]) return pictures[name];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:s->w pixelsHigh:s->h
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bytesPerRow:s->w * 4 bitsPerPixel:32];
    if (!rep.bitmapData) return nil;
    for (int y = 0; y < s->h; ++y)
        std::memcpy(rep.bitmapData + y * rep.bytesPerRow, atlas.rgba.data() + 4 * ((s->y + y) * atlas.W + s->x), s->w * 4);
    NSImage *image = [[NSImage alloc] initWithSize:NSMakeSize(s->w, s->h)];
    [image addRepresentation:rep];
    pictures[name] = image;
    return image;
}

void illustration(NSView *parent, const UiAtlas& atlas, const char *key, NSRect frame) {
    NSImage *picture = atlasPicture(atlas, key);
    if (!picture) return;
    NSImageView *art = [[NSImageView alloc] initWithFrame:frame];
    art.image = picture;
    art.imageScaling = NSImageScaleProportionallyUpOrDown;
    [art setAccessibilityElement:NO];
    [parent addSubview:art];
}

const char *pageArt(JournalPage page) {
    switch (page) {
        case JournalPage::Shop: return "jr_ic_lantern";
        case JournalPage::Supplies: return "jr_ic_new";
        case JournalPage::Gardens: case JournalPage::Replace: return "jr_ic_load";
        case JournalPage::Settings: return "jr_ic_settings";
        case JournalPage::FieldGuide: case JournalPage::Lesson: return "jr_ic_lily";
        case JournalPage::Creature: return "jr_ic_hand";
        default: return "jr_ic_notes";
    }
}

NSImage *rowPicture(const UiAtlas& atlas, JournalPage page, const JournalRow& row) {
    if (row.choices.empty()) return nil;
    const int action = row.choices.front().action;
    if ((page == JournalPage::Shop || page == JournalPage::Supplies) && action >= JournalProp)
        return atlasPicture(atlas, Game::unlockPicture({Unlock::Prop, action - JournalProp}));
    if (page == JournalPage::Supplies && action >= JournalSeed)
        return atlasPicture(atlas, Game::unlockPicture({Unlock::Seed, action - JournalSeed}));
    if (page != JournalPage::Home) return nil;
    switch (action) {
        case JournalSupplies: return atlasPicture(atlas, "jr_ic_new");
        case JournalShop: return atlasPicture(atlas, "jr_ic_lantern");
        case JournalGardens: case JournalSave: return atlasPicture(atlas, "jr_ic_load");
        case JournalSettings: return atlasPicture(atlas, "jr_ic_settings");
        case JournalFieldGuide: return atlasPicture(atlas, "jr_ic_lily");
        default: return atlasPicture(atlas, "jr_ic_notes");
    }
}

CGFloat addRow(HHJournalView *body, HHJournalActions *actions, const JournalRow& row,
               CGFloat inset, CGFloat width, CGFloat top, bool reading, NSImage *picture) {
    // A single action sits beside its description when there is room. Groups and narrow windows wrap below.
    CGFloat y = top + 9;
    NSButton *side = nil;
    if (width >= 370 && !row.label.empty() && row.choices.size() == 1)
        side = buttonFor(actions, row.choices.front(), width * .42);
    CGFloat pictureWidth = picture ? 48 : 0;
    if (picture) {
        NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(inset, top + 7, 40, 40)];
        icon.image = picture;
        icon.imageScaling = NSImageScaleProportionallyUpOrDown;
        [icon setAccessibilityElement:NO];
        [body addSubview:icon];
    }
    CGFloat textWidth = width - pictureWidth - (side ? NSWidth(side.frame) + 14 : 0);
    if (!row.label.empty())
        y = addText(body, row.label, inset + pictureWidth, y, textWidth, reading ? 17 : 15, NSFontWeightSemibold, ink()) + 3;
    if (!row.detail.empty())
        y = addText(body, row.detail, inset + pictureWidth, y, textWidth, reading ? 16 : 13, NSFontWeightRegular, mutedInk()) + 3;
    if (side) {
        y = MAX(y, top + 39);
        [side setFrameOrigin:NSMakePoint(inset + width - NSWidth(side.frame),
                                        floor((top + 9 + y - NSHeight(side.frame)) / 2))];
        [body addSubview:side];
    } else {
        CGFloat x = inset;
        for (const JournalChoice& choice : row.choices) {
            NSButton *button = buttonFor(actions, choice, width);
            if (x > inset && x + NSWidth(button.frame) > inset + width) {
                x = inset;
                y += 35;
            }
            [button setFrameOrigin:NSMakePoint(x, y)];
            [body addSubview:button];
            x = NSMaxX(button.frame) + 7;
        }
        if (!row.choices.empty()) y += 30;
    }
    CGFloat bottom = MAX(y, picture ? top + 46 : y) + 7;
    HHJournalCard *card = [[HHJournalCard alloc] initWithFrame:NSMakeRect(inset - 9, top, width + 18, bottom - top)];
    [card setAccessibilityElement:NO];
    [body addSubview:card positioned:NSWindowBelow relativeTo:nil];
    return bottom + 6;
}
}  // namespace

struct MacJournalPanel::Impl {
    NSWindow *parent;
    HHJournalSheet *sheet;
    HHJournalActions *actions;
    NSScrollView *scroll;
    JournalPage page = JournalPage::Closed;

    explicit Impl(GLFWwindow *window) : parent(glfwGetCocoaWindow(window)), sheet(nil),
                                        actions([HHJournalActions new]), scroll(nil) {}

    void dismiss() {
        actions.accepting = NO;
        actions.pending = 0;
        actions.buttons = nil;
        if (sheet.sheetParent) [sheet.sheetParent endSheet:sheet];
        [sheet orderOut:nil];
        [sheet close];
        scroll = nil;
        sheet = nil;
        page = JournalPage::Closed;
    }

    void titleScreen(const JournalView& model, const UiAtlas& atlas, CGFloat width, CGFloat height, NSInteger previousFocus) {
        scroll = nil;
        HHTitleView *root = [[HHTitleView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
        sheet.contentView = root;
        NSString *path = brandFile(@"heavenly-hollow-logo", @"png");
        CGFloat y = MIN(height * .66, height - 130);
        const CGFloat slotY = MIN(height * .57, y - 27);
        if (width >= 480 && height >= 340) {
            const CGFloat side = MIN(100, (width - 260) * .39);
            illustration(root, atlas, "jr_ic_lantern", NSMakeRect(24, y + 12, side, side));
            illustration(root, atlas, "jr_kuro_lie", NSMakeRect(width - side - 24, y + 28, side, side * .65));
        }
        NSImageView *logo = [[NSImageView alloc] initWithFrame:NSMakeRect(width * .08, 12, width * .84, MAX(28, slotY - 18))];
        logo.image = [[NSImage alloc] initWithContentsOfFile:path];
        logo.imageScaling = NSImageScaleProportionallyUpOrDown;
        logo.accessibilityLabel = @"Heavenly Hollow";
        [root addSubview:logo];
        if (!logo.image) addText(root, model.title, 24, 30, width - 48, 28, NSFontWeightBold, paper());
        NSTextField *slot = [NSTextField labelWithString:label(model.description)];
        slot.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
        slot.textColor = journalColor(0xD2DFDA);
        slot.alignment = NSTextAlignmentCenter;
        slot.frame = NSMakeRect(12, slotY, width - 24, 24);
        [root addSubview:slot];
        NSButton *focus = nil;
        for (const JournalChoice& choice : model.rows.front().choices) {
            NSButton *item = buttonFor(actions, choice, width - 40);
            const CGFloat buttonWidth = MIN(215, width - 40);
            item.frame = NSMakeRect((width - buttonWidth) / 2, y, buttonWidth, 36);
            [root addSubview:item];
            if (!focus || item.tag == previousFocus) focus = item;
            y += 42;
        }
        sheet.initialFirstResponder = focus;
        [sheet recalculateKeyViewLoop];
        if (!sheet.sheetParent) [parent beginSheet:sheet completionHandler:nil];
        [sheet makeFirstResponder:sheet.initialFirstResponder];
    }

    void show(const JournalView& model, JournalPage nextPage, const UiAtlas& atlas) {
        if (!parent) return;
        const bool samePage = page == nextPage;
        const CGFloat scrollTop = samePage ? NSMinY(scroll.contentView.bounds) : 0;
        NSInteger previousFocus = 0;
        if (samePage && [sheet.firstResponder isKindOfClass:[NSButton class]])
            previousFocus = ((NSButton *)sheet.firstResponder).tag;
        page = nextPage;
        actions.buttons = [NSMutableArray array];
        actions.accepting = YES;
        const CGFloat width = MAX(320, MIN(590, NSWidth(parent.contentView.bounds) - 24));
        const CGFloat height = MAX(215, MIN(510, NSHeight(parent.contentView.bounds) - 32));
        const CGFloat inset = width < 400 ? 14 : 24;
        if (!sheet) {
            sheet = [[HHJournalSheet alloc] initWithContentRect:NSMakeRect(0, 0, width, height)
                                                     styleMask:NSWindowStyleMaskTitled
                                                       backing:NSBackingStoreBuffered defer:NO];
            sheet.releasedWhenClosed = NO;
            sheet.titleVisibility = NSWindowTitleHidden;
            sheet.titlebarAppearsTransparent = YES;
            sheet.backgroundColor = paper();
            sheet.appearance = [NSAppearance appearanceNamed:NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast
                                                             ? NSAppearanceNameAccessibilityHighContrastAqua : NSAppearanceNameAqua];
            sheet.actions = actions;
        }
        sheet.title = label(model.title);
        [sheet setContentSize:NSMakeSize(width, height)];
        if (nextPage == JournalPage::Title) {
            titleScreen(model, atlas, width, height, previousFocus);
            return;
        }
        HHJournalView *root = [[HHJournalView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
        sheet.contentView = root;
        CGFloat top = height < 300 ? 48 : 64;
        HHJournalBanner *banner = [[HHJournalBanner alloc] initWithFrame:NSMakeRect(0, 0, width, top)];
        [root addSubview:banner];
        const CGFloat medal = top - 15;
        illustration(banner, atlas, pageArt(nextPage), NSMakeRect(inset, 7, medal, medal));
        const CGFloat textX = inset + medal + 10;
        const bool showKuro = width >= 460;
        const CGFloat titleWidth = width - textX - inset - (showKuro ? 78 : 0);
        NSTextField *heading = [NSTextField labelWithString:label(model.title)];
        heading.font = [NSFont fontWithName:@"Georgia-Bold" size:22] ?: [NSFont boldSystemFontOfSize:22];
        heading.textColor = journalColor(0xFFF5D9);
        heading.frame = NSMakeRect(textX, (top - 31) / 2, titleWidth, 31);
        [banner addSubview:heading];
        if (showKuro) illustration(banner, atlas, "jr_kuro_lie", NSMakeRect(width-inset-72, 5, 72, top-12));
        const CGFloat footer = height - 48;
        scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, top, width, MAX(40, footer - top - 6))];
        scroll.hasVerticalScroller = YES;
        scroll.autohidesScrollers = YES;
        scroll.backgroundColor = paper();
        scroll.drawsBackground = YES;
        [root addSubview:scroll];
        const CGFloat bodyWidth = scroll.contentSize.width;
        const CGFloat rowWidth = bodyWidth - 2 * inset;
        HHJournalView *body = [[HHJournalView alloc] initWithFrame:NSMakeRect(0, 0, bodyWidth, 0)];
        const bool reading = nextPage == JournalPage::Creature || nextPage == JournalPage::CreatureNotes;
        CGFloat y = 11;
        if (!model.description.empty())
            y = addText(body, model.description, inset, y, rowWidth, reading ? 16 : 13,
                        NSFontWeightRegular, mutedInk()) + 12;
        for (const JournalRow& row : model.rows) {
            NSImage *picture = rowPicture(atlas, nextPage, row);
            y = addRow(body, actions, row, inset, rowWidth, y, reading, picture);
        }
        [body setFrameSize:NSMakeSize(bodyWidth, MAX(y, scroll.contentSize.height))];
        scroll.documentView = body;
        [scroll.contentView scrollToPoint:NSMakePoint(0, MIN(scrollTop, MAX(0, y - scroll.contentSize.height)))];
        [scroll reflectScrolledClipView:scroll.contentView];

        NSView *divider = [[NSView alloc] initWithFrame:NSMakeRect(0, footer - 5, width, 1)];
        divider.wantsLayer = YES;
        divider.layer.backgroundColor = rim().CGColor;
        [root addSubview:divider];
        NSButton *back = nil;
        if (!model.back.empty()) {
            back = buttonFor(actions, {JournalBack, model.back}, (width - 2 * inset - 8) / 2);
            [back setFrameOrigin:NSMakePoint(inset, footer + 3)];
            [root addSubview:back];
        }
        NSButton *close = nil;
        if (!model.close.empty()) {
            close = buttonFor(actions, {JournalResume, model.close}, (width - 2 * inset - 8) / 2);
            [close setFrameOrigin:NSMakePoint(width - inset - NSWidth(close.frame), footer + 3)];
            [root addSubview:close];
        }
        // In the replacement confirmation, Return initially goes back. Replacing requires choosing that button.
        NSButton *focus = nextPage == JournalPage::Replace ? back : nextPage == JournalPage::Creature ? close : nil;
        for (NSButton *button in actions.buttons) {
            if (!button.enabled) continue;
            if (!focus || (previousFocus && button.tag == previousFocus)) focus = button;
        }
        sheet.initialFirstResponder = focus;
        [sheet recalculateKeyViewLoop];
        if (!sheet.sheetParent) [parent beginSheet:sheet completionHandler:nil];
        [sheet makeFirstResponder:focus];
    }
};

MacJournalPanel::MacJournalPanel(GLFWwindow *window) : impl_(std::make_unique<Impl>(window)) {}
MacJournalPanel::~MacJournalPanel() { impl_->dismiss(); }

bool MacJournalPanel::appActive() const {
    return NSApp.active && !impl_->parent.miniaturized;
}
void MacJournalPanel::moveFocus(int direction) {
    NSArray<NSButton*> *buttons = impl_->actions.buttons;
    NSInteger count = buttons.count;
    if (!count || !impl_->actions.accepting) return;
    NSUInteger selected = [buttons indexOfObject:(NSButton*)impl_->sheet.firstResponder];
    NSInteger index = selected == NSNotFound ? (direction > 0 ? -1 : 0) : NSInteger(selected);
    for (NSInteger step = 0; step < count; ++step) {
        index = (index + direction + count) % count;
        if (buttons[index].enabled) {
            [impl_->sheet makeFirstResponder:buttons[index]];
            break;
        }
    }
}
void MacJournalPanel::chooseFocused() {
    NSResponder *focus = impl_->sheet.firstResponder;
    if ([focus isKindOfClass:[NSButton class]] && [(NSButton*)focus isEnabled])
        [(NSButton*)focus performClick:nil];
}
void MacJournalPanel::scrollNotes(float amount) {
    if (!impl_->scroll || amount == 0) return;
    NSClipView *clip = impl_->scroll.contentView;
    NSPoint origin = clip.bounds.origin;
    origin.y = MAX(0, MIN(origin.y + amount, NSHeight(clip.documentView.bounds) - NSHeight(clip.bounds)));
    [clip scrollToPoint:origin];
    [impl_->scroll reflectScrolledClipView:clip];
}

void MacJournalPanel::sync(const MacJournal& journal, const Game& game, bool usingPad) {
    if (journal.isOpen()) impl_->show(journal.view(game, usingPad), journal.page(), game.uiAtlas);
    else impl_->dismiss();
}

int MacJournalPanel::nextAction() {
    int result = int(impl_->actions.pending);
    impl_->actions.pending = 0;
    return result;
}
