// juce-hotload's window on macOS, shown with the system's web view. One program, used in two ways:
//
// - juce-hotload.app, started with nothing: asks what to play (a plugin project or a built plugin), then runs the
//   engine, `juce-hotload play --json --attached`, from Contents/Helpers and shows its controls. The engine is a
//   process of its own, so nothing here can disturb the sound; it ends with the app.
// - juce-hotload-window URL, started by `juce-hotload play` in a terminal: the controls of that session. It ends when
//   the process that started it does.
//
// Closing the window leaves the sound playing; Quit (Cmd-Q) ends the session too. SIGUSR1 brings the window to the
// front. For checks: $JUCE_HOTLOAD_WINDOW_SNAPSHOT=<png> writes what the window shows every second (the end of the
// page with $JUCE_HOTLOAD_WINDOW_SCROLL set) and never takes the keyboard; $JUCE_HOTLOAD_APP_ARGS are more arguments
// for the engine.
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include <csignal>
#include <cstdlib>
#include <string_view>
#include <unistd.h>

static NSString* const kStartPage = @R"PAGE(<!doctype html><html lang="en"><head><meta charset="utf-8"><title>juce-hotload</title><style>
:root{--bg:#1c1d20;--card:#2a2c31;--ink:#e6e7e9;--dim:#a3a7ad;--line:#3a3d42;--mine:#ffd43b}
*{box-sizing:border-box;min-width:0}body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.45 -apple-system,"Helvetica Neue",Arial,sans-serif}
main{max-width:640px;margin:0 auto;padding:64px 28px}h1{font-size:30px;line-height:1.05;margin:0 0 8px}h2{font-size:16px;margin:36px 0 10px}
p{margin:0 0 20px;color:var(--dim)}button{font:inherit;color:inherit;background:var(--card);border:1px solid var(--line);border-radius:6px;padding:12px 16px;cursor:pointer;display:block;width:100%;text-align:left;margin:0 0 6px;overflow-wrap:anywhere}
button:hover{border-color:#6a6f77}:focus-visible{outline:2px solid #6aa8ff;outline-offset:1px}small{display:block;color:var(--dim);font-size:14px}
#open{background:var(--mine);color:#141414;border-color:var(--mine);font-weight:600}#say{background:#15161a;color:var(--ink);border:1px solid var(--line);border-radius:6px;padding:12px 16px;white-space:pre-wrap;overflow-wrap:anywhere;margin:0 0 20px;max-height:240px;overflow:auto}
</style></head><body><main><h1 id="title"></h1><p id="about"></p><div id="say" role="status" hidden></div><div id="choices"></div><button id="open">Open…</button>
<section id="recent" hidden><h2>Recent</h2><div id="list"></div></section></main><script>{
const $=i=>document.getElementById(i),send=m=>webkit.messageHandlers.app.postMessage(m),D=/*DATA*/null;
const row=(t,s,m)=>{const b=document.createElement('button');b.textContent=t;if(s){const x=document.createElement('small');x.textContent=s;b.append(x)}b.onclick=()=>send(m);return b};
$('title').textContent=D.title;$('about').textContent=D.about;$('open').hidden=D.busy;$('open').onclick=()=>send({open:true});
if(D.message){$('say').textContent=D.message;$('say').hidden=false}
for(const p of D.choices)$('choices').append(row(p,'',{path:D.path,plugin:p}));
if(D.recent.length&&!D.busy){$('recent').hidden=false;for(const r of D.recent)$('list').append(row(r.name,r.where,{path:r.path}))}
}</script></body></html>)PAGE";

@interface Controls : NSObject <NSApplicationDelegate, NSWindowDelegate, NSMenuDelegate, WKUIDelegate,
                                WKNavigationDelegate, WKScriptMessageHandler>
@property(strong) NSURL* url;          // where the controls are; nil while the start page is shown
@property BOOL standalone;             // the app, not a terminal session's window
@property(strong) NSTask* engine;
@property(strong) NSMutableString* errors;   // the end of what the engine said on stderr
@property(strong) NSString* playing;         // the path
@property BOOL asked;                  // the engine was told to stop
@property(copy) void (^afterEngine)(void);
@property(strong) NSString* pending;   // asked for before the window was there
@property(strong) id<NSObject> awake;
@property(strong) NSWindow* window;
@property(strong) WKWebView* web;
@property BOOL hostGone;
@end

@implementation Controls
- (void)applicationDidFinishLaunching:(NSNotification*)note {
    WKWebViewConfiguration* config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    if (self.standalone) [config.userContentController addScriptMessageHandler:self name:@"app"];
    self.web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1240, 860) configuration:config];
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
    // Dark, as the pages are: the title bar too, and nothing white before a page has drawn.
    NSColor* ground = [NSColor colorWithSRGBRed:0x1c / 255.0 green:0x1d / 255.0 blue:0x20 / 255.0 alpha:1];
    self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    self.window.backgroundColor = ground;
    self.web.underPageBackgroundColor = ground;
    self.window.contentMinSize = NSMakeSize(520, 400);
    self.window.contentView = self.web;
    [self.window center];
    [self.web addObserver:self forKeyPath:@"title" options:NSKeyValueObservingOptionNew context:nil];
    if (!self.standalone) [self.web loadRequest:[NSURLRequest requestWithURL:self.url]];
    else if (self.pending) [self play:self.pending plugin:nil];
    else [self showStart:nil choices:@[]];
    if (const char* png = std::getenv("JUCE_HOTLOAD_WINDOW_SNAPSHOT")) {
        [self.window orderFrontRegardless];   // a hidden one is not drawn
        NSString* file = @(png);
        const bool bottom = std::getenv("JUCE_HOTLOAD_WINDOW_SCROLL") != nullptr;   // the end of the page instead
        [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer*) {
            if (bottom) [self.web evaluateJavaScript:@"scrollTo(0,document.body.scrollHeight)" completionHandler:nil];
            [self.web takeSnapshotWithConfiguration:nil completionHandler:^(NSImage* image, NSError*) {
                if (!image) return;
                NSBitmapImageRep* bits = [NSBitmapImageRep imageRepWithData:image.TIFFRepresentation];
                [[bits representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:file atomically:YES];
            }];
        }];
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
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app { return !self.standalone; }
- (BOOL)applicationShouldHandleReopen:(NSApplication*)app hasVisibleWindows:(BOOL)visible {
    if (self.window.miniaturized) [self.window deminiaturize:nil];
    else [self show];
    return NO;
}
- (void)windowWillClose:(NSNotification*)note {
    if (!self.standalone) self.hostGone = YES;   // only the window goes: no quit is sent
}

// ---- The app: what to play, and the engine that plays it -----------------------------------------------------------

// The projects played lately, newest first, from what the engine remembers of each.
- (NSArray<NSDictionary*>*)recent {
    const char* moved = std::getenv("JUCE_HOTLOAD_STATE_DIR");
    NSURL* folder = moved && *moved ? [NSURL fileURLWithPath:@(moved)]
        : [[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject
              URLByAppendingPathComponent:@"juce-hotload/sessions"];
    NSArray<NSURL*>* files = [NSFileManager.defaultManager contentsOfDirectoryAtURL:folder
        includingPropertiesForKeys:@[NSURLContentModificationDateKey] options:0 error:nil] ?: @[];
    files = [files sortedArrayUsingComparator:^(NSURL* a, NSURL* b) {
        NSDate *x = nil, *y = nil;
        [a getResourceValue:&x forKey:NSURLContentModificationDateKey error:nil];
        [b getResourceValue:&y forKey:NSURLContentModificationDateKey error:nil];
        return [y ?: NSDate.distantPast compare:x ?: NSDate.distantPast];
    }];
    NSMutableArray* out = [NSMutableArray array];
    for (NSURL* f in files) {
        if (![f.pathExtension isEqual:@"json"]) continue;
        NSData* data = [NSData dataWithContentsOfURL:f];
        id j = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        NSString* path = [j isKindOfClass:NSDictionary.class] ? j[@"played"] : nil;
        if (![path isKindOfClass:NSString.class]) continue;
        path = path.stringByStandardizingPath;
        if ([path.lastPathComponent isEqual:@"."]) path = path.stringByDeletingLastPathComponent;
        if (![NSFileManager.defaultManager fileExistsAtPath:path]) continue;
        [out addObject:@{@"path": path, @"name": path.lastPathComponent,
                         @"where": path.stringByDeletingLastPathComponent.stringByAbbreviatingWithTildeInPath}];
        if (out.count == 8) break;
    }
    return out;
}
- (void)page:(NSDictionary*)data {
    self.url = nil;
    NSData* json = [NSJSONSerialization dataWithJSONObject:data options:0 error:nil];
    NSString* text = [[[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding]
        stringByReplacingOccurrencesOfString:@"<" withString:@"\\u003c"];
    [self.web loadHTMLString:[kStartPage stringByReplacingOccurrencesOfString:@"/*DATA*/null" withString:text] baseURL:nil];
}
- (void)showStart:(NSString*)message choices:(NSArray<NSString*>*)choices {
    [self page:@{@"title": choices.count ? @"Which plugin?" : @"What shall we play?",
                 @"about": choices.count ? @"This project makes several."
                     : @"Open your plugin project's folder (built once with CMake), or a built .vst3 or .clap. It plays, and every new build is swapped in while it does.",
                 @"message": message ?: @"", @"choices": choices, @"path": self.playing ?: @"", @"busy": @NO, @"recent": [self recent]}];
}
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)message {
    NSDictionary* m = message.body;
    if (!message.frameInfo.mainFrame || ![m isKindOfClass:NSDictionary.class]) return;
    if (m[@"open"]) [self openDocument:nil];
    else if ([m[@"path"] isKindOfClass:NSString.class]) [self play:m[@"path"] plugin:m[@"plugin"]];
}
- (void)openDocument:(id)sender {
    [self show];
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = YES;
    panel.message = @"Choose a plugin project's folder, or a built .vst3 or .clap";
    panel.prompt = @"Play";
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r) {
        if (r == NSModalResponseOK) [self play:panel.URL.path plugin:nil];
    }];
}
- (void)openRecent:(NSMenuItem*)item { [self show]; [self play:item.representedObject plugin:nil]; }
- (void)menuNeedsUpdate:(NSMenu*)menu {
    [menu removeAllItems];
    for (NSDictionary* r in [self recent]) {
        NSMenuItem* item = [menu addItemWithTitle:r[@"name"] action:@selector(openRecent:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = r[@"path"];
        item.toolTip = r[@"where"];
    }
}
- (void)application:(NSApplication*)app openURLs:(NSArray<NSURL*>*)urls {
    NSString* path = urls.firstObject.path;
    if (!path || !self.standalone) return;
    if (!self.web) self.pending = path;
    else [self play:path plugin:nil];
}
// Runs `then` once no engine is running, stopping (and so saving) the one that is.
- (void)stopEngineThen:(void (^)(void))then {
    if (!self.engine.running) return then();
    self.afterEngine = then;
    if (self.asked) return;
    self.asked = YES;
    [[self.engine.standardInput fileHandleForWriting] closeFile];   // --attached: that is its cue
    NSTask* engine = self.engine;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 12 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (engine.running) [engine terminate];
    });
}
- (void)play:(NSString*)path plugin:(NSString*)plugin {
    [self stopEngineThen:^{ [self start:path plugin:plugin]; }];
}
- (void)start:(NSString*)path plugin:(NSString*)plugin {
    self.playing = path;
    self.asked = NO;
    self.errors = [NSMutableString string];
    [self page:@{@"title": [NSString stringWithFormat:@"Opening %@…", path.lastPathComponent], @"about": @"", @"message": @"",
                 @"choices": @[], @"path": @"", @"busy": @YES, @"recent": @[]}];
    NSTask* t = [NSTask new];
    t.executableURL = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/juce-hotload"];
    NSMutableArray* args = [@[@"play", path, @"--json", @"--attached"] mutableCopy];
    if ([plugin isKindOfClass:NSString.class]) [args addObjectsFromArray:@[@"--plugin", plugin]];
    if (const char* more = std::getenv("JUCE_HOTLOAD_APP_ARGS")) [args addObjectsFromArray:[@(more) componentsSeparatedByString:@" "]];
    t.arguments = args;
    // An app does not get the terminal's PATH, and a project's CMake may look for its tools there.
    NSMutableDictionary* env = [NSProcessInfo.processInfo.environment mutableCopy];
    env[@"PATH"] = [NSString stringWithFormat:@"%@:/opt/homebrew/bin:/usr/local/bin", env[@"PATH"] ?: @"/usr/bin:/bin"];
    t.environment = env;
    t.currentDirectoryURL = [NSURL fileURLWithPath:NSHomeDirectory()];
    NSPipe *in = [NSPipe pipe], *out = [NSPipe pipe], *err = [NSPipe pipe];
    t.standardInput = in;
    t.standardOutput = out;
    t.standardError = err;
    NSMutableData* waiting = [NSMutableData data];
    out.fileHandleForReading.readabilityHandler = ^(NSFileHandle* f) {
        NSData* some = f.availableData;
        if (!some.length) { f.readabilityHandler = nil; return; }
        [waiting appendData:some];
        for (;;) {
            const NSRange end = [waiting rangeOfData:[NSData dataWithBytes:"\n" length:1] options:0 range:NSMakeRange(0, waiting.length)];
            if (end.location == NSNotFound) break;
            id event = [NSJSONSerialization JSONObjectWithData:[waiting subdataWithRange:NSMakeRange(0, end.location)] options:0 error:nil];
            [waiting replaceBytesInRange:NSMakeRange(0, end.location + 1) withBytes:nullptr length:0];
            if ([event isKindOfClass:NSDictionary.class]) dispatch_async(dispatch_get_main_queue(), ^{ [self heard:event from:t]; });
        }
    };
    err.fileHandleForReading.readabilityHandler = ^(NSFileHandle* f) {
        NSData* some = f.availableData;
        if (!some.length) { f.readabilityHandler = nil; return; }
        NSString* text = [[NSString alloc] initWithData:some encoding:NSUTF8StringEncoding];
        if (text) dispatch_async(dispatch_get_main_queue(), ^{
            if (t != self.engine) return;
            [self.errors appendString:text];
            if (self.errors.length > 4000) [self.errors deleteCharactersInRange:NSMakeRange(0, self.errors.length - 4000)];
        });
    };
    t.terminationHandler = ^(NSTask* done) {
        if (self.hostGone) _exit(0);   // quitting was waiting for this
        // A moment for its last words to arrive.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 5), dispatch_get_main_queue(), ^{ [self ended:done]; });
    };
    NSError* error = nil;
    self.engine = t;
    if (![t launchAndReturnError:&error]) {
        self.engine = nil;
        return [self showStart:error.localizedDescription choices:@[]];
    }
    self.awake = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep | NSActivityLatencyCritical
                                                              reason:@"Playing a plugin"];
}
- (void)heard:(NSDictionary*)event from:(NSTask*)task {
    if (task != self.engine) return;
    NSString* kind = event[@"event"];
    if ([kind isEqual:@"panel"]) {
        self.url = [NSURL URLWithString:event[@"url"]];
        [self.web loadRequest:[NSURLRequest requestWithURL:self.url]];
    } else if ([kind isEqual:@"choose"]) {
        [self showStart:nil choices:event[@"plugins"]];
        self.errors = nil;   // not a failure
    } else if ([kind isEqual:@"recordings"]) {
        [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:event[@"folder"]]];
    }
}
- (void)ended:(NSTask*)task {
    if (task != self.engine) return;
    self.engine = nil;
    if (self.awake) [NSProcessInfo.processInfo endActivity:self.awake];
    self.awake = nil;
    if (void (^then)(void) = self.afterEngine) {
        self.afterEngine = nil;
        return then();
    }
    if (!self.errors) return;   // a choice is on the screen
    NSString* why = [self.errors stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!why.length) why = [NSString stringWithFormat:@"%@ stopped playing.", self.playing.lastPathComponent];
    [self showStart:why choices:@[]];
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app {
    if (self.hostGone) return NSTerminateNow;
    self.hostGone = YES;
    if (self.standalone) {
        if (!self.engine.running) return NSTerminateNow;
        [self stopEngineThen:^{}];   // when it has ended, so does this
        return NSTerminateLater;
    }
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
    if (self.standalone && [to.scheme isEqual:@"about"]) return decide(WKNavigationActionPolicyAllow);   // the start page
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
        const bool terminal = argc > 1 && std::string_view(argv[1]).starts_with("http://127.0.0.1:");
        if (!terminal && !NSBundle.mainBundle.bundlePath.pathExtension.length) return 64;   // not inside an app
        const pid_t host = getppid();
        NSApplication* app = NSApplication.sharedApplication;
        static Controls* controls = [Controls new];
        controls.standalone = !terminal;
        if (terminal) controls.url = [NSURL URLWithString:@(argv[1])];
        std::signal(SIGPIPE, SIG_IGN);

        static dispatch_source_t gone, front;
        if (terminal) {
        gone = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, static_cast<uintptr_t>(host), DISPATCH_PROC_EXIT,
                                      dispatch_get_main_queue());
        dispatch_source_set_event_handler(gone, ^{ _exit(0); });
        dispatch_resume(gone);
        if (getppid() != host) return 0;   // it ended before we were watching
        }
        std::signal(SIGTERM, SIG_IGN);
        static dispatch_source_t stop;
        stop = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(stop, ^{
            [NSApp performSelector:@selector(terminate:) withObject:nil afterDelay:0];
        });
        if (!terminal) dispatch_resume(stop);
        else std::signal(SIGTERM, SIG_DFL);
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
        if (!terminal) {
            NSMenu* file = add_menu(bar, @"File");
            [file addItemWithTitle:@"Open…" action:@selector(openDocument:) keyEquivalent:@"o"];
            NSMenuItem* recent = [file addItemWithTitle:@"Open Recent" action:nil keyEquivalent:@""];
            recent.submenu = [[NSMenu alloc] initWithTitle:@"Open Recent"];
            recent.submenu.delegate = controls;
        }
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
