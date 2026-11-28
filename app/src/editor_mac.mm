// macOS view parenting for the editor: put the WebView's NSView into the view the host
// (or the standalone wrapper) gives through clap_gui.set_parent. Manual retain/release.
#import <AppKit/AppKit.h>

extern "C" bool cw_view_attach(void* parent, void* child, int width, int height) {
    NSView* p = (NSView*)parent;
    NSView* c = (NSView*)child;
    if (!p || !c) return false;
    [c setFrame:NSMakeRect(0, 0, width, height)];
    [c setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [p addSubview:c];
    return true;
}

extern "C" void cw_view_detach(void* child) {
    NSView* c = (NSView*)child;
    if (c && [c superview]) [c removeFromSuperview];
}

extern "C" void cw_view_set_size(void* child, int width, int height) {
    NSView* c = (NSView*)child;
    if (c) [c setFrameSize:NSMakeSize(width, height)];
}
