#include "MacWindow.h"
#include <ElaAppBar.h>
#include <QAbstractButton>
#include <QApplication>
#include <QPointer>
#include <QTimer>
#import <AppKit/AppKit.h>

// Workspace 的一体化标题栏方案。只让工具栏空白处接收原生拖动。
@interface AttendanceDragView : NSView {
@public
    QPointer<QWidget> host;
}
@end

@implementation AttendanceDragView
- (NSView*)hitTest:(NSPoint)point
{
    NSView* hit = [super hitTest:point];
    if (!hit || !host) return nil;
    NSView* content = self.superview;
    NSRect bounds = content.bounds;
    if (NSWidth(bounds) <= 0 || NSHeight(bounds) <= 0) return nil;
    const int x = (point.x - NSMinX(bounds)) * host->width() / NSWidth(bounds);
    const int y = (content.isFlipped ? point.y - NSMinY(bounds) : NSMaxY(bounds) - point.y)
        * host->height() / NSHeight(bounds);
    for (auto* child = host->childAt(x, y); child && child != host; child = child->parentWidget()) {
        if (qobject_cast<QAbstractButton*>(child) || child->cursor().shape() == Qt::WhatsThisCursor
            || !child->toolTip().isEmpty())
            return nil;
    }
    return hit;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }

- (void)mouseDown:(NSEvent*)event
{
    if (event.clickCount != 2) {
        [self.window performWindowDragWithEvent:event];
        return;
    }
    NSString* action = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleActionOnDoubleClick"];
    if ([action isEqualToString:@"Minimize"]) [self.window performMiniaturize:event];
    else if (![action isEqualToString:@"None"]) [self.window performZoom:event];
}
@end

static void unifyTitleBar(QWidget* window)
{
    auto* content = reinterpret_cast<NSView*>(window->winId());
    NSWindow* native = content.window;
    if (!native) return;
    native.styleMask |= NSWindowStyleMaskFullSizeContentView;
    native.titleVisibility = NSWindowTitleHidden;
    native.titlebarAppearsTransparent = YES;
    native.movableByWindowBackground = NO;
    if (@available(macOS 11.0, *)) native.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
    for (NSView* view in content.subviews)
        if ([view isKindOfClass:[AttendanceDragView class]]) return;

    constexpr CGFloat left = 76, height = 40;
    NSRect bounds = content.bounds;
    NSRect frame = NSMakeRect(left, content.isFlipped ? 0 : NSHeight(bounds) - height,
                              MAX(0, NSWidth(bounds) - left), height);
    auto* drag = [[[AttendanceDragView alloc] initWithFrame:frame] autorelease];
    drag->host = window;
    drag.autoresizingMask = NSViewWidthSizable | (content.isFlipped ? NSViewMaxYMargin : NSViewMinYMargin);
    [content addSubview:drag positioned:NSWindowAbove relativeTo:nil];
}

static void hideElaTitleBar(QWidget* window)
{
    if (auto* bar = window->findChild<ElaAppBar*>(QString(), Qt::FindDirectChildrenOnly)) {
        bar->setAppBarHeight(0);
        bar->hide();
    }
}

void configureMacWindow(QWidget* window)
{
    hideElaTitleBar(window);
    window->setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint
        | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint | Qt::WindowFullscreenButtonHint);
    if (QApplication::platformName() != QStringLiteral("cocoa")) return;
    unifyTitleBar(window);
    QTimer::singleShot(0, window, [window] { unifyTitleBar(window); });
}

void configureMacDialog(QWidget* dialog)
{
    hideElaTitleBar(dialog);
    dialog->setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint
        | Qt::WindowCloseButtonHint);
}
