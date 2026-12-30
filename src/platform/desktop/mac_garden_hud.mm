#include "mac_garden_hud.h"
#include "mac_garden_input.h"
#include "core/assets.h"
#import <Cocoa/Cocoa.h>
#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#include <algorithm>
#include <cmath>
#include <string>

// Child panels keep AppKit text and controls crisp above GLFW's OpenGL drawable. Only their small bounds
// receive clicks. The rest of the window keeps its normal GLFW mouse and keyboard handling.
namespace {
NSColor* rgb(unsigned value) {
    return [NSColor colorWithSRGBRed:((value >> 16) & 255) / 255.0
                               green:((value >> 8) & 255) / 255.0
                                blue:(value & 255) / 255.0
                               alpha:1.0];
}
NSColor* ink() {
    return rgb(0x2B392F);
}
NSColor* pine() {
    return rgb(0x375A43);
}
NSColor* paper() {
    return rgb(0xFAF4E4);
}
NSColor* muted() {
    return rgb(0x586150);
}
NSFont* type(CGFloat size, NSFontWeight weight) {
    return [NSFont systemFontOfSize:size weight:weight];
}

NSString* stringValue(const std::string& value) {
    return [NSString stringWithUTF8String:value.c_str()] ?: @"";
}
void rounded(NSRect rect, CGFloat radius, NSColor* color) {
    [color setFill];
    [[NSBezierPath bezierPathWithRoundedRect:rect xRadius:radius yRadius:radius] fill];
}
void drawText(NSString* value, NSRect rect, NSFont* font, NSColor* color, NSTextAlignment alignment) {
    NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.alignment = alignment;
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    [value drawInRect:rect
        withAttributes:@{
            NSFontAttributeName : font,
            NSForegroundColorAttributeName : color,
            NSParagraphStyleAttributeName : paragraph
        }];
}
CGFloat wrappedHeight(NSString* text, NSFont* font, CGFloat width) {
    NSRect bounds = [text boundingRectWithSize:NSMakeSize(std::max<CGFloat>(1, width), CGFLOAT_MAX)
                                       options:NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingUsesFontLeading
                                    attributes:@{NSFontAttributeName : font}];
    return std::ceil(bounds.size.height) + 2;
}
NSTextField* label(NSFont* font, NSColor* color) {
    NSTextField* field = [NSTextField wrappingLabelWithString:@""];
    field.font = font;
    field.textColor = color;
    field.selectable = NO;
    field.maximumNumberOfLines = 0;
    field.lineBreakMode = NSLineBreakByWordWrapping;
    return field;
}
NSArray<NSString*>* toolNames(bool zh) {
    return zh ? @[ @"手", @"铲子", @"水壶", @"桶", @"耙子", @"种子", @"锄头", @"剪刀", @"地料袋" ]
              : @[ @"Hand", @"Scoop", @"Water", @"Bucket", @"Rake", @"Seeds", @"Hoe", @"Shears", @"Ground" ];
}
// Tool and navigation symbols use the same stroke weight, including the tools without a system symbol.
void toolIcon(int index, NSRect box, NSColor* color) {
    static const char* portraits[] = {nullptr, "tool_scoop", "tool_bottle", nullptr, "tool_rake", "tool_pouch", "tool_hoe", nullptr, "tool_sack"};
    if (index >= 0 && index < 9 && portraits[index]) {
        static NSImage* images[9];
        static bool tried[9] = {};
        if (!tried[index]) {
            tried[index] = true;
            std::vector<uint8_t> bytes;
            const std::string path = std::string("mac/equipment/") + portraits[index] + ".png";
            if (loadAsset(path.c_str(), bytes))
                images[index] = [[NSImage alloc] initWithData:[NSData dataWithBytes:bytes.data() length:bytes.size()]];
        }
        if (images[index]) {
            [images[index] drawInRect:NSInsetRect(box, -4, -4) fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                            fraction:1 respectFlipped:YES hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
            return;
        }
    }
    NSArray<NSString*>* symbols = @[
        @"hand.raised.fill", @"", @"drop.fill", @"", @"", @"leaf.fill", @"", @"scissors", @"bag.fill",
        @"book.closed.fill", @"questionmark.circle", @""
    ];
    NSString* name = symbols[index];
    if (name.length) {
        NSImageSymbolConfiguration* config = [NSImageSymbolConfiguration configurationWithPaletteColors:@[ color ]];
        NSImage* symbol = [[NSImage imageWithSystemSymbolName:name
                                     accessibilityDescription:nil] imageWithSymbolConfiguration:config];
        if (symbol) {
            NSSize size = symbol.size;
            CGFloat scale = std::min(box.size.width / size.width, box.size.height / size.height);
            NSRect dest = NSMakeRect(NSMidX(box) - size.width * scale / 2, NSMidY(box) - size.height * scale / 2,
                                     size.width * scale, size.height * scale);
            [symbol drawInRect:dest
                      fromRect:NSZeroRect
                     operation:NSCompositingOperationSourceOver
                      fraction:1
                respectFlipped:YES
                         hints:nil];
            return;
        }
    }
    [NSGraphicsContext saveGraphicsState];
    NSAffineTransform* transform = [NSAffineTransform transform];
    [transform translateXBy:box.origin.x yBy:box.origin.y];
    [transform scaleXBy:box.size.width / 24.0 yBy:box.size.height / 24.0];
    [transform concat];
    NSBezierPath* path = [NSBezierPath bezierPath];
    path.lineWidth = 2;
    path.lineJoinStyle = NSLineJoinStyleRound;
    path.lineCapStyle = NSLineCapStyleRound;
    auto move = [&](CGFloat x, CGFloat y) { [path moveToPoint:NSMakePoint(x, y)]; };
    auto line = [&](CGFloat x, CGFloat y) { [path lineToPoint:NSMakePoint(x, y)]; };
    if (index == 1) { // Scoop, angled down into the garden
        move(17, 3);
        line(20, 6);
        line(12, 14);
        line(10, 12);
        [path closePath];
        move(10, 10);
        line(14, 14);
        line(10, 20);
        line(4, 21);
        line(5, 15);
        [path closePath];
    } else if (index == 11) { // Brass awning over a little garden stall.
        rounded(NSMakeRect(4, 9, 16, 12), 2, pine());
        rounded(NSMakeRect(7, 12, 10, 5), 1, paper());
        move(5, 3); line(19, 3); line(22, 9); line(2, 9); [path closePath];
        [rgb(0xDAAA55) setFill];
        [path fill];
        [path removeAllPoints];
        move(9, 4); line(8, 8);
        move(15, 4); line(16, 8);
    } else if (index == 3) {
        move(4, 9);
        line(20, 9);
        line(18, 20);
        line(6, 20);
        [path closePath];
        [path moveToPoint:NSMakePoint(6, 9)];
        [path curveToPoint:NSMakePoint(18, 9) controlPoint1:NSMakePoint(6, 0) controlPoint2:NSMakePoint(18, 0)];
    } else if (index == 4) {
        move(12, 2);
        line(12, 13);
        move(4, 13);
        line(20, 13);
        for (CGFloat x : {4., 8., 12., 16., 20.}) {
            move(x, 13);
            line(x, 20);
        }
    } else if (index == 6) {
        move(19, 2);
        line(7, 16);
        move(5, 13);
        line(12, 20);
        line(16, 17);
        line(9, 10);
        [path closePath];
    } else {
        [path appendBezierPathWithOvalInRect:NSMakeRect(5, 5, 14, 14)];
    }
    [color setStroke];
    [path stroke];
    [NSGraphicsContext restoreGraphicsState];
}
} // namespace

@interface HHGardenPanel : NSPanel
@end
@implementation HHGardenPanel
- (BOOL)canBecomeKeyWindow {
    return NO;
}
- (BOOL)canBecomeMainWindow {
    return NO;
}
@end

@interface HHGardenCard : NSView
@end
@implementation HHGardenCard
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)isOpaque {
    return NO;
}
- (void)drawRect:(NSRect)dirty {
    NSRect frame = NSInsetRect(self.bounds, .5, .5);
    rounded(frame, 13, paper());
    NSBezierPath* border = [NSBezierPath bezierPathWithRoundedRect:frame xRadius:13 yRadius:13];
    [NSGraphicsContext saveGraphicsState];
    [border addClip];
    NSGradient* vellum = [[NSGradient alloc] initWithStartingColor:rgb(0xFFFAE9) endingColor:rgb(0xEEE2C7)];
    [vellum drawInRect:frame angle:90];
    [NSGraphicsContext restoreGraphicsState];
    [rgb(0xAC9464) setStroke];
    border.lineWidth = 1;
    [border stroke];
}
@end

@interface HHGardenButton : NSButton
@property(nonatomic) NSInteger iconIndex;
@property(nonatomic) BOOL selectedTool;
@end
@implementation HHGardenButton {
    NSTrackingArea* _tracking;
    BOOL _hovering;
}
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return NO;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    return YES;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking)
        [self removeTrackingArea:_tracking];
    _tracking = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:_tracking];
}
- (void)mouseEntered:(NSEvent*)event {
    _hovering = YES;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent*)event {
    _hovering = NO;
    self.needsDisplay = YES;
}
- (void)highlight:(BOOL)flag {
    [super highlight:flag];
    self.needsDisplay = YES;
}
- (void)setSelectedTool:(BOOL)value {
    if (_selectedTool == value)
        return;
    _selectedTool = value;
    self.needsDisplay = YES;
    [self setAccessibilityValue:value ? @1 : @0];
}
- (void)drawRect:(NSRect)dirty {
    NSRect r = self.bounds;
    NSColor* foreground = self.selectedTool ? paper() : ink();
    if (self.selectedTool) {
        rounded(NSInsetRect(r, 1, 1), 9, pine());
        NSBezierPath* rim = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(r, 3, 3) xRadius:7 yRadius:7];
        [rgb(0xAAAB77) setStroke];
        [rim stroke];
    }
    else if (_hovering || self.highlighted)
        rounded(NSInsetRect(r, 1, 1), 9, rgb(0xE6E8D8));
    if (self.iconIndex < 9) {
        toolIcon((int)self.iconIndex, NSMakeRect(NSMidX(r) - 11, 7, 22, 22), foreground);
        NSString* shortcut = [NSString stringWithFormat:@"%ld", (long)self.iconIndex];
        drawText(shortcut, NSMakeRect(NSWidth(r) - 17, 4, 12, 13), type(10, NSFontWeightSemibold),
                 self.selectedTool ? rgb(0xD4E0BF) : muted(), NSTextAlignmentCenter);
        drawText(self.title, NSMakeRect(2, 32, NSWidth(r) - 4, 19), type(12, NSFontWeightSemibold), foreground,
                 NSTextAlignmentCenter);
    } else {
        toolIcon((int)self.iconIndex, NSMakeRect(7, (NSHeight(r) - 17) / 2, 17, 17), pine());
        drawText(self.title, NSMakeRect(29, (NSHeight(r) - 17) / 2, NSWidth(r) - 32, 18),
                 type(13, NSFontWeightSemibold), ink(), NSTextAlignmentLeft);
    }
}
@end

namespace {
HHGardenPanel* panel() {
    HHGardenPanel* p =
        [[HHGardenPanel alloc] initWithContentRect:NSMakeRect(0, 0, 200, 58)
                                         styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                           backing:NSBackingStoreBuffered
                                             defer:NO];
    p.releasedWhenClosed = NO;
    p.opaque = NO;
    p.backgroundColor = [NSColor clearColor];
    p.hasShadow = YES;
    p.hidesOnDeactivate = NO;
    p.becomesKeyOnlyIfNeeded = YES;
    p.movable = NO;
    p.collectionBehavior = NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorTransient;
    p.contentView = [[HHGardenCard alloc] initWithFrame:NSMakeRect(0, 0, 200, 58)];
    p.contentView.accessibilityElement = NO;
    return p;
}
HHGardenButton* button(NSInteger icon, id target, SEL action) {
    HHGardenButton* b = [[HHGardenButton alloc] initWithFrame:NSZeroRect];
    b.bordered = NO;
    b.iconIndex = icon;
    b.target = target;
    b.action = action;
    [b setButtonType:NSButtonTypeMomentaryPushIn];
    b.focusRingType = NSFocusRingTypeNone;
    return b;
}
void setVisible(NSWindow* parent, NSPanel* p, BOOL show) {
    if (show && !p.parentWindow) {
        [parent addChildWindow:p ordered:NSWindowAbove];
        [p orderFront:nil];
    }
    if (!show && p.parentWindow) {
        [parent removeChildWindow:p];
        [p orderOut:nil];
    }
}
} // namespace

@interface HHGardenOverlay : NSObject {
  @public
    NSWindow* parent;
    HHGardenPanel* belt;
    HHGardenPanel* nav;
    HHGardenPanel* goal;
    HHGardenPanel* controls;
    NSTextField* hintLabel;
    NSTextField* goalLabel;
    NSTextField* goalTitle;
    NSTextField* rewardLabel;
    NSTextField* helpTitle;
    NSArray<NSTextField*>* helpKeys;
    NSArray<NSTextField*>* helpDescriptions;
    HHGardenButton* toolButtons[9];
    HHGardenButton* shopButton;
    HHGardenButton* journalButton;
    HHGardenButton* helpButton;
    NSButton* done;
    NSPopUpButton* packetMenu;
    NSButton* packetPrev;
    NSButton* packetNext;
    int currentPacket, pendingPacket;
    unsigned packets;
    NSInteger pendingTool;
    int lanternPoints;
    BOOL pendingShop, pendingJournal, showingHelp, inJournal, chinese, wasMiniaturized, usingPad;
    int selected;
    unsigned mask;
    std::string hint, objective, reward;
    NSRect lastContent;
}
- (instancetype)initWithParent:(NSWindow*)window;
- (void)layout;
- (void)setLabels;
- (void)visibility;
- (void)dispose;
@end

@implementation HHGardenOverlay
- (instancetype)initWithParent:(NSWindow*)window {
    if (!(self = [super init]))
        return nil;
    parent = window;
    currentPacket = pendingPacket = -1;
    pendingTool = -1;
    lanternPoints = -1;
    selected = -1;
    belt = panel();
    nav = panel();
    goal = panel();
    controls = panel();
    goal.ignoresMouseEvents = YES;
    hintLabel = label(type(13, NSFontWeightMedium), ink());
    [belt.contentView addSubview:hintLabel];
    packetMenu = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    packetMenu.target = self;
    packetMenu.action = @selector(pickPacket:);
    packetMenu.font = type(13, NSFontWeightSemibold);
    packetPrev = [NSButton buttonWithTitle:@"‹" target:self action:@selector(turnPacket:)];
    packetNext = [NSButton buttonWithTitle:@"›" target:self action:@selector(turnPacket:)];
    for (NSControl* control in @[packetPrev, packetMenu, packetNext]) {
        // The toolbelt has a fixed light paper surface, including in macOS dark mode.
        control.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
        [belt.contentView addSubview:control];
    }
    goalTitle = label(type(11, NSFontWeightBold), pine());
    [goal.contentView addSubview:goalTitle];
    goalLabel = label(type(14, NSFontWeightSemibold), ink());
    [goal.contentView addSubview:goalLabel];
    rewardLabel = label(type(13, NSFontWeightMedium), pine());
    [goal.contentView addSubview:rewardLabel];
    for (int i = 0; i < 9; ++i) {
        toolButtons[i] = button(i, self, @selector(chooseTool:));
        [belt.contentView addSubview:toolButtons[i]];
    }
    shopButton = button(11, self, @selector(openShop:));
    [nav.contentView addSubview:shopButton];
    journalButton = button(9, self, @selector(openJournal:));
    helpButton = button(10, self, @selector(help:));
    [nav.contentView addSubview:journalButton];
    [nav.contentView addSubview:helpButton];
    helpTitle = label(type(19, NSFontWeightBold), ink());
    [controls.contentView addSubview:helpTitle];
    NSMutableArray* keys = [NSMutableArray array];
    NSMutableArray* descriptions = [NSMutableArray array];
    for (int i = 0; i < 8; ++i) {
        NSTextField* key = label(type(12, NSFontWeightSemibold), pine());
        NSTextField* description = label(type(13, NSFontWeightRegular), ink());
        [keys addObject:key];
        [descriptions addObject:description];
        [controls.contentView addSubview:key];
        [controls.contentView addSubview:description];
    }
    helpKeys = keys;
    helpDescriptions = descriptions;
    done = [NSButton buttonWithTitle:@"" target:self action:@selector(help:)];
    done.bezelStyle = NSBezelStyleRounded;
    [controls.contentView addSubview:done];
    [self setLabels];
    return self;
}
- (void)setLabels {
    belt.title = chinese ? @"园艺工具" : @"Garden tools";
    nav.title = chinese ? @"花园导航" : @"Garden navigation";
    goal.title = chinese ? @"当前目标" : @"Garden goal";
    controls.title = chinese ? @"园艺操作" : @"Garden controls";
    NSArray* names = toolNames(chinese);
    for (int i = 0; i < 9; ++i) {
        toolButtons[i].title = names[i];
        toolButtons[i].needsDisplay = YES;
        toolButtons[i].accessibilityLabel = [NSString stringWithFormat:@"%@ (%d)", names[i], i];
        toolButtons[i].toolTip = toolButtons[i].accessibilityLabel;
    }
    packetMenu.accessibilityLabel = chinese ? @"选择种子或地面材料" : @"Choose a seed or terrain packet";
    packetPrev.accessibilityLabel = chinese ? @"上一包" : @"Previous packet";
    packetNext.accessibilityLabel = chinese ? @"下一包" : @"Next packet";
    packetPrev.toolTip = usingPad ? @"D-pad ←" : @"[";
    packetNext.toolTip = usingPad ? @"D-pad →" : @"]";
    shopButton.title = [NSString stringWithFormat:chinese ? @"商店 · %d" : @"Shop · %d", std::max(0, lanternPoints)];
    shopButton.toolTip = chinese ? @"摆件商店 (B / 手柄 Y)" : @"Prop shop (B / controller Y)";
    shopButton.accessibilityLabel = [NSString stringWithFormat:@"%@, %d %@", shopButton.toolTip, std::max(0, lanternPoints),
                                     chinese ? @"灯笼点数" : @"Lantern Points"];
    journalButton.title = chinese ? @"手记" : @"Journal";
    journalButton.toolTip = chinese ? @"手记 (J)" : @"Garden journal (J)";
    helpButton.title = chinese ? @"操作" : @"Controls";
    helpButton.toolTip = chinese ? @"操作指南 (H)" : @"Garden controls (H)";
    journalButton.accessibilityLabel = journalButton.toolTip;
    helpButton.accessibilityLabel = helpButton.toolTip;
    goalTitle.stringValue = chinese ? @"当前目标" : @"Garden goal";
    helpTitle.stringValue = usingPad ? (chinese ? @"手柄操作" : @"Controller") : (chinese ? @"园艺操作" : @"Garden controls");
    done.title = chinese ? @"关闭" : @"Done";
    NSArray* keys = chinese
        ? @[@"点击或按住", @"空手", @"Shift + 点击", @"数字键 0–8", @"WASD / 右键", @"滚动", @"J / H / B", @"Esc"]
        : @[@"Click or hold", @"Hand", @"Shift-click", @"Keys 0–8", @"WASD / drag", @"Scroll", @"J / H / B", @"Esc"];
    NSArray* descriptions = chinese
        ? @[@"小铲：点击挖土，按住挖更多，再点击倒土。喷水瓶：点击喷一下，按住持续喷。", @"点击查看，长按抚摸。双击卡片放大，点击灯笼查看主人。",
            @"使用工具的另一种动作；空手时可给合适的小动物喂食。", @"选择工具。使用袋子时，按 [ 或 ] 切换种子或地面材料。",
            @"WASD 平移镜头。右键拖动、⌥ 拖动或方向键旋转。", @"双指上下滑动可缩放，左右滑动可旋转。按 F 恢复初始视角。",
            @"打开手记 / 操作指南 / 商店。",  @"返回或切换到手。⌘Q 退出。"]
        : @[@"Hold Scoop to widen the dig. Click again to drop. Tap Water to squirt or hold to spray.",
            @"Click to inspect, hold to pet. Double-click a card to read. Click a lantern to meet its owner.",
            @"Use a tool’s alternate action, or offer food with Hand when a visitor is hungry.",
            @"Choose a tool. With either bag, [ and ] cycle its contents.", @"WASD pans. Right-drag, Option-drag or arrow keys orbit.",
            @"Scroll to zoom. Swipe sideways with two fingers to orbit. F resets the view.",
            @"Open the journal, controls, or prop shop.", @"Go back or switch to Hand. ⌘Q quits."];
    if (usingPad) {
        keys = chinese ? @[@"左摇杆", @"A / ×", @"X / □", @"LB / RB", @"右摇杆", @"LT / RT", @"菜单 / 分享 / Y", @"B / ○"]
                       : @[@"Left stick", @"A / ×", @"X / □", @"LB / RB", @"Right stick", @"LT / RT", @"Menu / View / Y", @"B / ○"];
        descriptions = chinese ? @[@"移动花园光圈。", @"使用工具或查看访客；按住可抚摸或浇水。",
            @"使用另一种动作，如倒土或喂食。", @"切换工具。方向键左右切换袋中的种子或地面材料。", @"旋转视角；按下以复位。在手记中滚动。", @"拉远 / 拉近。",
            @"打开手记 / 操作指南。Y / △ 打开商店。方向键选择，A / × 确认。", @"返回或放下工具。"]
            : @[@"Aim the garden ring.", @"Use or inspect. Hold to pet or water.", @"Pour, mist, or offer food.",
                @"Cycle tools (L1 / R1). D-pad ← / → cycles bag contents.", @"Orbit. Press to reset. Scroll inside the journal.",
                @"Zoom out / in. On PlayStation use L2 / R2.", @"Journal / controls. Y / △ opens Shop. D-pad chooses, A / × confirms.",
                @"Go back, cancel placement, or select Hand."];
    }
    for (NSUInteger i = 0; i < keys.count; ++i) {
        helpKeys[i].stringValue = keys[i];
        helpDescriptions[i].stringValue = descriptions[i];
    }
}
- (void)pickPacket:(NSPopUpButton*)sender {
    pendingPacket = (int)sender.selectedItem.tag;
}
- (void)turnPacket:(NSButton*)sender {
    NSInteger count = packetMenu.numberOfItems;
    if (count < 2) return;
    NSInteger next = (packetMenu.indexOfSelectedItem + (sender == packetNext ? 1 : -1) + count) % count;
    [packetMenu selectItemAtIndex:next];
    pendingPacket = (int)packetMenu.selectedItem.tag;
}
- (void)chooseTool:(HHGardenButton*)sender {
    pendingTool = sender.iconIndex;
    showingHelp = NO;
    [self visibility];
}
- (void)openShop:(id)sender {
    pendingShop = YES;
    showingHelp = NO;
    [self visibility];
}
- (void)openJournal:(id)sender {
    pendingJournal = YES;
    showingHelp = NO;
    [self visibility];
}
- (void)help:(id)sender {
    showingHelp = !showingHelp;
    [self visibility];
}
- (void)visibility {
    BOOL active = !inJournal && !parent.miniaturized;
    setVisible(parent, belt, active);
    setVisible(parent, nav, active);
    BOOL hasGoalOrReward = (!objective.empty() && objective != hint) || !reward.empty();
    BOOL behindHelp = showingHelp && NSIntersectsRect(goal.frame, controls.frame);
    setVisible(parent, goal, active && hasGoalOrReward && !behindHelp);
    setVisible(parent, controls, active && showingHelp);
}
- (void)layout {
    // NSWindow's screen coordinates are in points. Retina and external displays need no manual scaling.
    NSRect content = [parent convertRectToScreen:[parent.contentView convertRect:parent.contentView.bounds toView:nil]];
    lastContent = content;
    CGFloat margin = 12, width = NSWidth(content), availableWidth = std::max<CGFloat>(124, width - 2 * margin);
    unsigned shown = 0;
    for (int i = 0; i < 9; ++i) {
        bool visible = (mask & (1u << i)) != 0;
        toolButtons[i].hidden = !visible;
        shown += visible;
        toolButtons[i].selectedTool = selected == i;
    }
    int columns = std::max(1, std::min((int)shown, (int)((availableWidth - 12) / 60)));
    int rows = std::max(1, ((int)shown + columns - 1) / columns);
    CGFloat cellWidth = std::min<CGFloat>(67, (availableWidth - 12) / columns);
    CGFloat beltWidth = std::min<CGFloat>(availableWidth, std::max<CGFloat>(350, columns * cellWidth + 12));
    CGFloat hintHeight = hint.empty() ? 0 : wrappedHeight(hintLabel.stringValue, hintLabel.font, beltWidth - 26);
    CGFloat toolY = hintHeight ? 8 + hintHeight + 4 : 5;
    packetMenu.hidden = packetPrev.hidden = packetNext.hidden = !packets;
    if (packets) {
        const CGFloat pickerWidth = std::min<CGFloat>(200, beltWidth - 88);
        const CGFloat x = (beltWidth - pickerWidth) / 2;
        packetPrev.frame = NSMakeRect(x-35,toolY,31,26);
        packetMenu.frame = NSMakeRect(x,toolY,pickerWidth,26);
        packetNext.frame = NSMakeRect(x+pickerWidth+4,toolY,31,26);
        toolY += 30;
    }
    CGFloat beltHeight = toolY + rows * 53 + 5;
    hintLabel.frame = NSMakeRect(13, 8, beltWidth - 26, hintHeight);
    int n = 0;
    for (int i = 0; i < 9; ++i)
        if (!toolButtons[i].hidden) {
            int row = n / columns, count = std::min(columns, (int)shown - row * columns);
            CGFloat rowX = (beltWidth - count * cellWidth) / 2;
            toolButtons[i].frame = NSMakeRect(rowX + (n % columns) * cellWidth, toolY + row * 53, cellWidth, 52);
            ++n;
        }
    [belt setFrame:NSMakeRect(NSMidX(content) - beltWidth / 2, NSMinY(content) + margin, beltWidth, beltHeight)
           display:NO];

    NSDictionary* navTextStyle = @{NSFontAttributeName:type(13, NSFontWeightSemibold)};
    // Leave space for the icon, separate text insets and glyph overhang in either language.
    CGFloat journalWidth = 44 + std::ceil([journalButton.title sizeWithAttributes:navTextStyle].width);
    CGFloat helpWidth = 44 + std::ceil([helpButton.title sizeWithAttributes:navTextStyle].width);
    shopButton.hidden = lanternPoints < 0;
    CGFloat shopWidth = shopButton.hidden ? 0 : 44 + std::ceil([shopButton.title sizeWithAttributes:navTextStyle].width);
    CGFloat navWidth = 8 + shopWidth + journalWidth + helpWidth, navHeight = 36;
    [nav setFrame:NSMakeRect(NSMaxX(content) - margin - navWidth, NSMaxY(content) - margin - navHeight, navWidth,
                            navHeight) display:NO];
    shopButton.frame = NSMakeRect(4, 3, shopWidth, navHeight - 6);
    journalButton.frame = NSMakeRect(4 + shopWidth, 3, journalWidth, navHeight - 6);
    helpButton.frame = NSMakeRect(4 + shopWidth + journalWidth, 3, helpWidth, navHeight - 6);

    CGFloat goalWidth = std::min<CGFloat>(reward.empty() ? 310 : 350, availableWidth);
    CGFloat goalTop = NSMaxY(content) - margin;
    if (goalWidth + navWidth + 3 * margin > width) {
        goalTop -= navHeight + 6;
        // Use the free strip under navigation at compact widths instead of growing a tall reward column.
        if (!reward.empty())
            goalWidth = availableWidth;
    }
    CGFloat textWidth = goalWidth - 26;
    CGFloat textY = 8;
    goalTitle.hidden = objective.empty();
    goalLabel.hidden = objective.empty();
    if (!objective.empty()) {
        goalTitle.frame = NSMakeRect(13, textY, textWidth, 16);
        textY += 16;
        CGFloat objectiveHeight = wrappedHeight(goalLabel.stringValue, goalLabel.font, textWidth);
        goalLabel.frame = NSMakeRect(13, textY, textWidth, objectiveHeight);
        textY += objectiveHeight;
    }
    rewardLabel.hidden = reward.empty();
    if (!reward.empty()) {
        if (!objective.empty())
            textY += 4;
        CGFloat rewardHeight = wrappedHeight(rewardLabel.stringValue, rewardLabel.font, textWidth);
        rewardLabel.frame = NSMakeRect(13, textY, textWidth, rewardHeight);
        textY += rewardHeight;
    }
    CGFloat goalHeight = textY + 8;
    [goal setFrame:NSMakeRect(NSMinX(content) + margin, goalTop - goalHeight, goalWidth, goalHeight) display:NO];

    CGFloat helpW = std::min<CGFloat>(390, availableWidth), y = 52;
    helpTitle.frame = NSMakeRect(15, 14, helpW - 32, 27);
    CGFloat keyWidth = std::min<CGFloat>(92, helpW * .33), descWidth = helpW - keyWidth - 43;
    for (NSUInteger i = 0; i < helpKeys.count; ++i) {
        CGFloat h = std::max(wrappedHeight(helpDescriptions[i].stringValue, helpDescriptions[i].font, descWidth),
                             wrappedHeight(helpKeys[i].stringValue, helpKeys[i].font, keyWidth));
        helpKeys[i].frame = NSMakeRect(16, y, keyWidth, h);
        helpDescriptions[i].frame = NSMakeRect(26 + keyWidth, y, descWidth, h);
        y += h + 9;
    }
    done.frame = NSMakeRect(helpW - 84, y, 68, 26);
    CGFloat helpH = y + 37;
    [controls setFrame:NSMakeRect(NSMaxX(content) - margin - helpW, NSMaxY(content) - margin - navHeight - 6 - helpH,
                                  helpW, helpH)
               display:NO];
}
- (void)dispose {
    for (NSPanel* p in @[ belt, nav, goal, controls ]) {
        setVisible(parent, p, NO);
        [p close];
    }
}
@end

namespace MacGardenHUD {
std::string toolLabel(int key, bool chinese) {
    NSArray<NSString*>* names = toolNames(chinese);
    if (key < 0 || NSUInteger(key) >= names.count) return {};
    return names[NSUInteger(key)].UTF8String;
}
static HHGardenOverlay* overlay;
void attach(GLFWwindow* window) {
    detach();
    if (window)
        overlay = [[HHGardenOverlay alloc] initWithParent:glfwGetCocoaWindow(window)];
}
void detach() {
    [overlay dispose];
    overlay = nil;
}
void update(int tool, unsigned available, const std::string& hint, bool journal, bool chinese,
            const std::string& objective, const std::string& reward, bool usingPad, int packet, unsigned packets, int lanternPoints) {
    if (!overlay)
        return;
    @autoreleasepool {
        bool changed = overlay->mask != available || overlay->selected != tool || overlay->chinese != chinese ||
                       overlay->hint != hint || overlay->objective != objective || overlay->reward != reward ||
                       overlay->inJournal != journal || overlay->usingPad != usingPad ||
                       overlay->packets != packets || overlay->currentPacket != packet || overlay->lanternPoints != lanternPoints;
        NSWindow* parent = overlay->parent;
        NSRect frame = [parent convertRectToScreen:[parent.contentView convertRect:parent.contentView.bounds
                                                                            toView:nil]];
        BOOL miniaturized = parent.miniaturized;
        if (!changed && overlay->wasMiniaturized == miniaturized && NSEqualRects(frame, overlay->lastContent))
            return;
        if (overlay->packets != packets || overlay->chinese != chinese) {
            [overlay->packetMenu removeAllItems];
            for (int k = 0; k < MacGardenInput::kPackets; ++k) if (packets & (1u << k)) {
                [overlay->packetMenu addItemWithTitle:stringValue(MacGardenInput::packetName(k))];
                overlay->packetMenu.lastItem.tag = k;
            }
            overlay->packets = packets;
            overlay->packetPrev.enabled = overlay->packetNext.enabled = overlay->packetMenu.numberOfItems > 1;
        }
        overlay->currentPacket = packet;
        if (packets) [overlay->packetMenu selectItemWithTag:packet];
        if (overlay->chinese != chinese || overlay->usingPad != usingPad || overlay->lanternPoints != lanternPoints) {
            overlay->lanternPoints = lanternPoints;
            overlay->chinese = chinese;
            overlay->usingPad = usingPad;
            [overlay setLabels];
        }
        if (overlay->hint != hint) {
            overlay->hint = hint;
            overlay->hintLabel.stringValue = stringValue(hint);
        }
        if (overlay->objective != objective) {
            overlay->objective = objective;
            overlay->goalLabel.stringValue = stringValue(objective);
        }
        if (overlay->reward != reward) {
            overlay->reward = reward;
            overlay->rewardLabel.stringValue = stringValue(reward);
        }
        overlay->wasMiniaturized = miniaturized;
        overlay->selected = tool;
        overlay->mask = available;
        overlay->inJournal = journal;
        if (journal)
            overlay->showingHelp = NO;
        [overlay layout];
        [overlay visibility];
    }
}
int takePacket() {
    if (!overlay) return -1;
    int packet = overlay->pendingPacket;
    overlay->pendingPacket = -1;
    return packet;
}
int takeTool() {
    if (!overlay)
        return -1;
    int tool = (int)overlay->pendingTool;
    overlay->pendingTool = -1;
    return tool;
}
bool takeShop() {
    if (!overlay) return false;
    bool requested = overlay->pendingShop;
    overlay->pendingShop = NO;
    return requested;
}
bool takeJournal() {
    if (!overlay)
        return false;
    bool requested = overlay->pendingJournal;
    overlay->pendingJournal = NO;
    return requested;
}
void toggleHelp() {
    if (overlay && !overlay->inJournal)
        [overlay help:nil];
}
bool dismissHelp() {
    if (!helpOpen())
        return false;
    overlay->showingHelp = NO;
    [overlay visibility];
    return true;
}
bool helpOpen() {
    return overlay && overlay->showingHelp;
}
static bool coversPoint(NSPoint screenPoint) {
    if (!overlay || overlay->inJournal)
        return false;
    auto contains = [&](NSPanel* panel) { return panel.visible && NSPointInRect(screenPoint, panel.frame); };
    return contains(overlay->belt) || contains(overlay->nav) || contains(overlay->controls);
}

bool pointerOverUI() {
    @autoreleasepool {
        return coversPoint([NSEvent mouseLocation]);
    }
}

bool pointerOverUIAt(GLFWwindow* window, double x, double y) {
    if (!window || !overlay || overlay->inJournal)
        return false;
    @autoreleasepool {
        NSWindow* native = glfwGetCocoaWindow(window);
        if (native != overlay->parent)
            return false;
        NSView* content = native.contentView;
        NSRect bounds = content.bounds;
        NSPoint point = NSMakePoint(NSMinX(bounds) + x, content.isFlipped ? NSMinY(bounds) + y : NSMaxY(bounds) - y);
        return coversPoint([native convertPointToScreen:[content convertPoint:point toView:nil]]);
    }
}

bool clickPosition(GLFWwindow* window, double& x, double& y, int* clickCount) {
    if (!window)
        return false;
    @autoreleasepool {
        NSEvent* event = NSApp.currentEvent;
        NSWindow* native = glfwGetCocoaWindow(window);
        if (!event || !native || event.windowNumber != native.windowNumber)
            return false;
        switch (event.type) {
        case NSEventTypeLeftMouseDown:
            if (clickCount) *clickCount = int(event.clickCount);
            break;
        case NSEventTypeRightMouseDown:
        case NSEventTypeOtherMouseDown:
        case NSEventTypeLeftMouseUp:
        case NSEventTypeRightMouseUp:
        case NSEventTypeOtherMouseUp:
        case NSEventTypeMouseMoved:
        case NSEventTypeLeftMouseDragged:
        case NSEventTypeRightMouseDragged:
        case NSEventTypeOtherMouseDragged:
            break;
        default:
            return false;
        }
        NSView* content = native.contentView;
        NSRect bounds = content.bounds;
        NSPoint point = [content convertPoint:event.locationInWindow fromView:nil];
        x = point.x - NSMinX(bounds);
        y = content.isFlipped ? point.y - NSMinY(bounds) : NSMaxY(bounds) - point.y;
        return true;
    }
}
} // namespace MacGardenHUD
