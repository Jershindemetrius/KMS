#include "MacOSNativeApp.hpp"

#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include <string>

@interface KMSAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property (strong) NSWindow *window;
@property (strong) WKWebView *webView;
@property (assign) uint16_t port;
@end

@implementation KMSAppDelegate

- (instancetype)initWithPort:(uint16_t)p {
    self = [super init];
    if (self) {
        _port = p;
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    NSRect frame = NSMakeRect(100, 100, 1360, 860);
    NSUInteger styleMask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:styleMask
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    [self.window setTitle:@"Karunya Monitoring System (KMS) — Campus Management Console"];
    [self.window setMinSize:NSMakeSize(1000, 650)];
    [self.window center];
    [self.window setDelegate:self];

    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    self.webView = [[WKWebView alloc] initWithFrame:[[self.window contentView] bounds] configuration:config];
    [self.webView setAutoresizingMask:NSViewWidthSizable | NSViewHeightSizable];
    [[self.window contentView] addSubview:self.webView];

    NSString *urlString = [NSString stringWithFormat:@"http://127.0.0.1:%u/desktop", self.port];
    NSURL *url = [NSURL URLWithString:urlString];
    NSURLRequest *request = [NSURLRequest requestWithURL:url];
    [self.webView loadRequest:request];

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    return YES;
}

- (void)windowWillClose:(NSNotification *)notification {
    [NSApp terminate:nil];
}

@end

namespace kms::server::gui {

int MacOSNativeApp::run(uint16_t httpPort) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

        KMSAppDelegate *delegate = [[KMSAppDelegate alloc] initWithPort:httpPort];
        [NSApp setDelegate:delegate];

        // 1. Create Main Menu Bar
        id menubar = [NSMenu new];
        id appMenuItem = [NSMenuItem new];
        [menubar addItem:appMenuItem];
        [NSApp setMainMenu:menubar];

        // 2. Application Menu (About, Hide, Quit)
        id appMenu = [NSMenu new];
        id appName = @"Karunya Monitoring System";
        id quitTitle = [@"Quit " stringByAppendingString:appName];
        id quitMenuItem = [[NSMenuItem alloc] initWithTitle:quitTitle
                                                     action:@selector(terminate:)
                                              keyEquivalent:@"q"];
        [appMenu addItem:quitMenuItem];
        [appMenuItem setSubmenu:appMenu];

        // 3. Edit Menu (Cut, Copy, Paste, Select All)
        id editMenuItem = [NSMenuItem new];
        [menubar addItem:editMenuItem];
        id editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"]];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"]];
        [editMenu addItem:[NSMenuItem separatorItem]];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"]];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"]];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"]];
        [editMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"]];
        [editMenuItem setSubmenu:editMenu];

        // 4. Window Menu (Minimize, Zoom)
        id windowMenuItem = [NSMenuItem new];
        [menubar addItem:windowMenuItem];
        id windowMenu = [[NSMenu alloc] initWithTitle:@"Window"];
        [windowMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"]];
        [windowMenu addItem:[[NSMenuItem alloc] initWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""]];
        [windowMenuItem setSubmenu:windowMenu];

        [NSApp run];
    }
    return 0;
}

} // namespace kms::server::gui

#else

namespace kms::server::gui {

int MacOSNativeApp::run(uint16_t /*httpPort*/) {
    return 0;
}

} // namespace kms::server::gui

#endif
