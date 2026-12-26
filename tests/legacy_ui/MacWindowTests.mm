#include <QWidget>
#import <AppKit/AppKit.h>

bool toggleNativeZoom(QWidget* window)
{
    NSWindow* native = reinterpret_cast<NSView*>(window->winId()).window;
    if (!native || !native.titlebarAppearsTransparent
        || !(native.styleMask & NSWindowStyleMaskFullSizeContentView)) return false;
    for (auto button : {NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton}) {
        NSButton* control = [native standardWindowButton:button];
        if (!control || control.hidden || !control.enabled) return false;
    }
    [native performZoom:nil];
    return true;
}
