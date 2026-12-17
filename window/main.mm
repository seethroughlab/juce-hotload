// juce-hotload-window URL: the controls of a running `juce-hotload play` in a window of their own (macOS), shown with
// the system's web view. A process of its own, so nothing here can disturb the sound. It ends when the process that
// started it does. Closing the window leaves the sound playing; Quit (Cmd-Q) ends the session too.
//
// SIGUSR1 brings the window back to the front. $JUCE_HOTLOAD_WINDOW_SNAPSHOT=<png> writes what the window shows after
// three seconds, without taking the keyboard (for checks).
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <csignal>
#include <cstdlib>
#include <unistd.h>

@interface Controls : NSObject <NSApplicationDelegate, NSWindowDelegate, WKUIDelegate, WKNavigationDelegate>
@property(strong) NSURL* url;
@property(strong) NSWindow* window;
@property(strong) WKWebView* web;
@property BOOL hostGone;
@end

@implementation Controls
- (void)applicationDidFinishLaunching:(NSNotification*)note {
    WKWebViewConfiguration* config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    self.web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1040, 820) configuration:config];
    self.web.UIDelegate = self;
    self.web.navigationDelegate = self;
    self.window = [[NSWindow alloc] initWithContentRect:self.web.frame
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                        NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    self.window.title = @"juce-hotload";
    self.window.contentMinSize = NSMakeSize(520, 400);
    self.window.contentView = self.web;
    [self.window center];
    [self.web addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:nil];
    [self.web loadRequest:[NSURLRequest requestWithURL:self.url]];
    if (const char* png = std::getenv("JUCE_HOTLOAD_WINDOW_SNAPSHOT")) {
        [self.window orderFrontRegardless];   // a hidden one is not drawn
        NSString* file = @(png);
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            [self.web takeSnapshotWithConfiguration:nil completionHandler:^(NSImage* image, NSError* error) {
                if (!image) { NSLog(@"no snapshot: %@", error); return; }
                NSBitmapImageRep* bits = [NSBitmapImageRep imageRepWithData:image.TIFFRepresentation];
                [[bits representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:file atomically:YES];
            }];
        });
        return;
    }
    [self.window setFrameAutosaveName:@"controls"];
    [self show];
}
- (void)show {
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
- (void)observeValueForKeyPath:(NSString*)path ofObject:(id)object change:(NSDictionary*)change context:(void*)context {
    if (self.web.title.length) self.window.title = self.web.title;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app { return YES; }
- (void)windowWillClose:(NSNotification*)note { self.hostGone = YES; }   // only the window goes: no quit is sent
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
    if (self.hostGone) return NSTerminateNow;
    self.hostGone = YES;
    NSMutableURLRequest* q = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:@"command" relativeToURL:self.url]];
    q.HTTPMethod = @"POST";
    q.timeoutInterval = 2;
    q.HTTPBody = [@"quit" dataUsingEncoding:NSUTF8StringEncoding];
    [q setValue:@"1" forHTTPHeaderField:@"X-Hotload"];
    [[NSURLSession.sharedSession dataTaskWithRequest:q completionHandler:^(NSData*, NSURLResponse*, NSError*) {
        _exit(0);   // asked, or there is nobody left to ask
    }] resume];
    return NSTerminateLater;
}
// Only the controls are ever shown here.
- (void)webView:(WKWebView*)web decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL* to = action.request.URL;
    decide([to.host isEqual:self.url.host] && [to.port isEqual:self.url.port] ? WKNavigationActionPolicyAllow
                                                                              : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView*)web runOpenPanelWithParameters:(WKOpenPanelParameters*)parameters
    initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void (^)(NSArray<NSURL*>*))done {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = parameters.allowsMultipleSelection;
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r) {
        done(r == NSModalResponseOK ? panel.URLs : nil);
    }];
}
@end

static NSMenu* add_menu(NSMenu* bar, NSString* title) {
    NSMenuItem* item = [bar addItemWithTitle:title action:nil keyEquivalent:@""];
    return item.submenu = [[NSMenu alloc] initWithTitle:title];
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc < 2) return 64;
        const pid_t host = getppid();
        NSApplication* app = NSApplication.sharedApplication;
        static Controls* controls = [Controls new];
        controls.url = [NSURL URLWithString:@(argv[1])];
        if (!controls.url.host) return 64;

        static dispatch_source_t gone, front;
        gone = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, static_cast<uintptr_t>(host), DISPATCH_PROC_EXIT,
                                      dispatch_get_main_queue());
        dispatch_source_set_event_handler(gone, ^{ _exit(0); });
        dispatch_resume(gone);
        if (getppid() != host) return 0;   // it ended before we were watching
        std::signal(SIGUSR1, SIG_IGN);
        front = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGUSR1, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(front, ^{
            [controls.window deminiaturize:nil];
            [controls show];
        });
        dispatch_resume(front);

        NSMenu* bar = [NSMenu new];
        NSMenu* own = add_menu(bar, @"juce-hotload");
        [own addItemWithTitle:@"Hide juce-hotload" action:@selector(hide:) keyEquivalent:@"h"];
        [own addItem:NSMenuItem.separatorItem];
        [own addItemWithTitle:@"Stop Playing and Quit" action:@selector(terminate:) keyEquivalent:@"q"];
        NSMenu* edit = add_menu(bar, @"Edit");
        [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
        [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
        [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
        [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
        [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
        NSMenu* windows = add_menu(bar, @"Window");
        [windows addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
        [windows addItemWithTitle:@"Close (Keeps Playing)" action:@selector(performClose:) keyEquivalent:@"w"];
        app.mainMenu = bar;
        app.windowsMenu = windows;
        app.delegate = controls;
        [app setActivationPolicy:std::getenv("JUCE_HOTLOAD_WINDOW_SNAPSHOT") ? NSApplicationActivationPolicyAccessory
                                                                             : NSApplicationActivationPolicyRegular];
        [app run];
    }
    return 0;
}
