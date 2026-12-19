// juce-hotload's window on macOS. The controls are drawn natively (ui/panel.h, polling the engine's /state as the web
// page does); the start page, what to play, is still shown with the system's web view. One program, used in two ways:
//
// - juce-hotload.app, started with nothing: asks what to play (a plugin project or a built plugin), then runs the
//   engine, `juce-hotload play --json --attached`, from Contents/Helpers and shows its controls. The engine is a
//   process of its own, so nothing here can disturb the sound; it ends with the app.
// - juce-hotload-window URL, started by `juce-hotload play` in a terminal: the controls of that session. It ends when
//   the process that started it does.
//
// Closing the window leaves the sound playing; Quit (Cmd-Q) ends the session too. SIGUSR1 brings the window to the
// front. For checks: $JUCE_HOTLOAD_WINDOW_SNAPSHOT=<png> writes what the window shows every second and never takes
// the keyboard; $JUCE_HOTLOAD_APP_ARGS are more arguments for the engine.
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <WebKit/WebKit.h>

#include "gui/mac/view.h"
#include "ui/panel.h"
#include "ui/theme.h"

#include <csignal>
#include <memory>
#include <string>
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


// The controls' view: the panel drawn by the GUI base, a search field over it, and MIDI files dropped on it.
@interface PanelView : STLGuiView
@property(copy) void (^dropped)(NSArray<NSURL*>*);
@property(copy) void (^clicked)(void);   // after the panel has handled a click (it may have changed side)
@end
@implementation PanelView
- (void)mouseDown:(NSEvent*)e {
    [self.window makeFirstResponder:self];   // Space plays and pauses
    [super mouseDown:e];
    if (self.clicked) self.clicked();
}
- (NSArray<NSURL*>*)midiIn:(id<NSDraggingInfo>)info {
    NSArray<NSURL*>* urls = [info.draggingPasteboard readObjectsForClasses:@[NSURL.class]
                                                                   options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    NSMutableArray* out = [NSMutableArray array];
    for (NSURL* u in urls)
        if ([@[@"mid", @"midi"] containsObject:u.pathExtension.lowercaseString]) [out addObject:u];
    return out;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)info {
    return [self midiIn:info].count ? NSDragOperationCopy : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)info {
    NSArray* urls = [self midiIn:info];
    if (urls.count && self.dropped) self.dropped(urls);
    return urls.count > 0;
}
@end

@interface Controls : NSObject <NSApplicationDelegate, NSWindowDelegate, NSMenuDelegate, WKUIDelegate,
                                WKNavigationDelegate, WKScriptMessageHandler, NSTextFieldDelegate>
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
@property(strong) PanelView* view;          // the controls, once an engine's are there
@property(strong) NSTextField* search;
@property(strong) NSTextField* tempo;       // while the tempo is being typed
@property(strong) NSURLSession* session;
@property NSUInteger polls;                 // which controls a poll is for (a new engine starts again)
@property BOOL hostGone;
@end

@implementation Controls {
    std::unique_ptr<hotload::ui::Panel> panel_;
}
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
    if (!self.standalone) [self showControls];
    else if (self.pending) [self play:self.pending plugin:nil];
    else [self showStart:nil choices:@[]];
    if (const char* png = std::getenv("JUCE_HOTLOAD_WINDOW_SNAPSHOT")) {
        [self.window orderFrontRegardless];   // a hidden one is not drawn
        NSString* file = @(png);
        [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer*) {
            if (self.window.contentView == self.view) {
                [[[self.view imageAtScale:2] representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
                    writeToFile:file atomically:YES];
                return;
            }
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
    if (self.web.title.length && self.window.contentView == self.web) self.window.title = self.web.title;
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
    ++self.polls;   // no more polling of the controls that were shown
    self.window.contentView = self.web;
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
        [self showControls];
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

// ---- The controls: drawn natively, from the engine's /state --------------------------------------------------------

- (NSMutableURLRequest*)request:(NSString*)path body:(NSData*)body {
    NSMutableURLRequest* q = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:path relativeToURL:self.url]];
    q.timeoutInterval = 2;
    if (body) {
        q.HTTPMethod = @"POST";
        q.HTTPBody = body;
        [q setValue:@"1" forHTTPHeaderField:@"X-Hotload"];   // the engine takes posts only with this
    }
    return q;
}
- (void)post:(NSString*)path text:(const std::string&)text {
    if (!self.url) return;
    NSData* body = [NSData dataWithBytes:text.data() length:text.size()];
    [[self.session dataTaskWithRequest:[self request:path body:body]] resume];
}
- (void)showControls {
    if (!self.session) {
        NSURLSessionConfiguration* c = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        c.HTTPMaximumConnectionsPerHost = 4;
        self.session = [NSURLSession sessionWithConfiguration:c];
    }
    if (!self.view) [self makeView];
    panel_->set_lost();
    self.window.contentView = self.view;
    [self.window makeFirstResponder:self.view];
    [self poll:++self.polls];
    [self fetchPlugins:self.polls];
}
- (void)makeView {
    hotload::ui::install_theme();
    panel_ = std::make_unique<hotload::ui::Panel>();
    hotload::ui::Panel* p = panel_.get();
    self.view = [[PanelView alloc] initWithFrame:self.web.frame delegate:p fontSize:15.f];
    [self.view registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    __weak Controls* weak = self;
    self.view.dropped = ^(NSArray<NSURL*>* urls) { [weak sendMidi:urls]; };
    self.view.clicked = ^{ [weak placeSearch]; };

    NSTextField* q = [NSTextField new];
    q.bezeled = NO;
    q.drawsBackground = NO;
    q.focusRingType = NSFocusRingTypeNone;
    q.font = [NSFont systemFontOfSize:13];
    q.textColor = [NSColor colorWithSRGBRed:0xe6 / 255.0 green:0xe7 / 255.0 blue:0xe9 / 255.0 alpha:1];
    q.placeholderAttributedString = [[NSAttributedString alloc] initWithString:@"Search patterns and MIDI files"
        attributes:@{NSForegroundColorAttributeName: [NSColor colorWithSRGBRed:0x8f / 255.0 green:0x94 / 255.0 blue:0x9a / 255.0 alpha:1],
                     NSFontAttributeName: q.font}];
    q.cell.scrollable = YES;
    q.delegate = self;
    [self.view addSubview:q];
    self.search = q;
    [self placeSearch];

    p->command = [weak](const std::string& c) { [weak post:@"command" text:c]; };
    p->play_note = [weak](int key) { [weak post:@"note" text:std::to_string(key)]; };
    p->add_files = [weak] { [weak chooseMidi]; };
    p->clear_search = [weak] { weak.search.stringValue = @""; };
    p->midi_menu = [weak](stl::gui::Rect at) { [weak midiMenuAt:at]; };
    p->focus_search = [weak] { [weak.window makeFirstResponder:weak.search]; };
    p->save_prefs = [](const nlohmann::json& prefs) {
        [NSUserDefaults.standardUserDefaults setObject:@(prefs.dump().c_str()) forKey:@"plugins"];
    };
    if (NSString* saved = [NSUserDefaults.standardUserDefaults stringForKey:@"plugins"]) {
        const auto prefs = nlohmann::json::parse(saved.UTF8String, nullptr, false);
        if (prefs.is_object()) p->set_prefs(prefs);
    }
    p->edit_tempo = [weak](stl::gui::Rect at, const std::string& now) { [weak editTempoAt:at now:now]; };
}
// The search field sits in the well the panel draws for it, which moves down when the bar takes two rows.
- (void)placeSearch {
    const stl::gui::Rect r = panel_->search_rect();
    const NSRect want = NSMakeRect(r.x + 8, r.y + 6, r.w - 16, r.h - 10);
    if (!NSEqualRects(self.search.frame, want)) self.search.frame = want;
    NSString* says = @(panel_->search_placeholder().c_str());
    if (![self.search.placeholderAttributedString.string isEqualToString:says])
        self.search.placeholderAttributedString = [[NSAttributedString alloc] initWithString:says
            attributes:@{NSForegroundColorAttributeName: [NSColor colorWithSRGBRed:0x8f / 255.0 green:0x94 / 255.0 blue:0x9a / 255.0 alpha:1],
                         NSFontAttributeName: self.search.font}];
}
// The installed plugins, asked again every second while the engine is still reading new ones.
- (void)fetchPlugins:(NSUInteger)which {
    if (which != self.polls || !self.url) return;
    __weak Controls* weak = self;
    [[self.session dataTaskWithRequest:[self request:@"plugins" body:nil]
                     completionHandler:^(NSData* data, NSURLResponse*, NSError*) {
        dispatch_async(dispatch_get_main_queue(), ^{
            Controls* me = weak;
            if (!me || which != me.polls) return;
            if (data) {
                me->panel_->set_plugins(std::string(static_cast<const char*>(data.bytes), data.length));
                [me.view redraw];
            }
            if (me->panel_->plugins_scanning())
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(),
                               ^{ [weak fetchPlugins:which]; });
        });
    }] resume];
}
- (void)controlTextDidChange:(NSNotification*)note {
    if (note.object == self.search) {
        panel_->set_search(self.search.stringValue.UTF8String ?: "");
        [self.view redraw];
    }
}
- (void)controlTextDidEndEditing:(NSNotification*)note {
    if (note.object != self.tempo) return;
    NSTextField* t = self.tempo;
    self.tempo = nil;
    const double bpm = t.stringValue.doubleValue;
    if ([note.userInfo[@"NSTextMovement"] integerValue] != NSTextMovementCancel && bpm >= 20 && bpm <= 400)
        [self post:@"command" text:"tempo " + std::string(t.stringValue.UTF8String)];
    [t removeFromSuperview];
    [self.window makeFirstResponder:self.view];
}
- (BOOL)control:(NSControl*)c textView:(NSTextView*)tv doCommandBySelector:(SEL)sel {
    if (c == self.tempo && sel == @selector(cancelOperation:)) {   // Escape: leave the tempo as it was
        self.tempo.stringValue = @"";
        [self.window makeFirstResponder:self.view];
        return YES;
    }
    if (c == self.search && panel_->plugins_side() &&
        (sel == @selector(moveUp:) || sel == @selector(moveDown:) || sel == @selector(insertNewline:))) {
        stl::gui::KeyEvent e;
        e.key = sel == @selector(moveUp:) ? stl::gui::Key::Up : sel == @selector(moveDown:) ? stl::gui::Key::Down
                                                                                           : stl::gui::Key::Return;
        if (panel_->key_down(e)) [self.view redraw];
        return YES;
    }
    if (c == self.search && sel == @selector(cancelOperation:)) {   // Escape: clear the search
        self.search.stringValue = @"";
        panel_->set_search("");
        [self.view redraw];
        return YES;
    }
    return NO;
}
- (void)editTempoAt:(stl::gui::Rect)at now:(const std::string&)now {
    if (self.tempo) return;
    NSTextField* t = [NSTextField new];
    t.frame = NSMakeRect(at.x + at.w - 76, at.y + 5, 70, at.h - 10);
    t.alignment = NSTextAlignmentRight;
    t.font = [NSFont monospacedDigitSystemFontOfSize:14 weight:NSFontWeightRegular];
    t.stringValue = @(now.c_str());
    t.delegate = self;
    t.bezeled = NO;
    t.backgroundColor = [NSColor colorWithSRGBRed:0x15 / 255.0 green:0x16 / 255.0 blue:0x1a / 255.0 alpha:1];
    t.textColor = NSColor.whiteColor;
    [self.view addSubview:t];
    self.tempo = t;
    [self.window makeFirstResponder:t];
    [t selectText:nil];
}
- (void)poll:(NSUInteger)which {
    if (which != self.polls || !self.url) return;
    __weak Controls* weak = self;
    [[self.session dataTaskWithRequest:[self request:@"state" body:nil]
                     completionHandler:^(NSData* data, NSURLResponse* r, NSError* error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            Controls* me = weak;
            if (!me || which != me.polls) return;
            const NSInteger status = [r isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse*)r).statusCode : 0;
            const bool changed = !error && status == 200 && data
                ? me->panel_->set_state(std::string(static_cast<const char*>(data.bytes), data.length))
                : me->panel_->set_lost();
            if (changed) {
                const std::string title = me->panel_->title();
                me.window.title = @(title.c_str());
                [me.view redraw];
                dispatch_async(dispatch_get_main_queue(), ^{ [me placeSearch]; });   // after the draw: the bar's height
            }
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_MSEC), dispatch_get_main_queue(),
                           ^{ [weak poll:which]; });
        });
    }] resume];
}
- (void)midiMenuAt:(stl::gui::Rect)at {
    NSMenu* m = [NSMenu new];
    for (const auto& c : panel_->midi_choices()) {
        NSMenuItem* item = [m addItemWithTitle:@(c.label.c_str()) action:@selector(menuCommand:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = @(c.command.c_str());
        item.state = c.chosen ? NSControlStateValueOn : NSControlStateValueOff;
    }
    [m popUpMenuPositioningItem:nil atLocation:NSMakePoint(at.x, at.y + at.h + 2) inView:self.view];
}
- (void)menuCommand:(NSMenuItem*)item {
    [self post:@"command" text:std::string([item.representedObject UTF8String])];
}
- (void)chooseMidi {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = YES;
    panel.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"mid"], [UTType typeWithFilenameExtension:@"midi"]];
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r) {
        if (r == NSModalResponseOK) [self sendMidi:panel.URLs];
    }];
}
// Each file to the engine, into the folder (and genre) chosen in the browser.
- (void)sendMidi:(NSArray<NSURL*>*)urls {
    const std::string into = panel_->drop_into();
    NSCharacterSet* ok = NSCharacterSet.URLQueryAllowedCharacterSet.mutableCopy;
    [(NSMutableCharacterSet*)ok removeCharactersInString:@"&=+?/"];
    for (NSURL* u in urls) {
        NSData* data = [NSData dataWithContentsOfURL:u];
        NSString* name = u.lastPathComponent;
        NSString* path = [NSString stringWithFormat:@"midi?name=%@", [name stringByAddingPercentEncodingWithAllowedCharacters:ok]];
        if (!into.empty())
            path = [path stringByAppendingFormat:@"&group=%@", [@(into.c_str()) stringByAddingPercentEncodingWithAllowedCharacters:ok]];
        NSMutableURLRequest* q = [self request:path body:data ?: [NSData data]];
        [q setValue:@"audio/midi" forHTTPHeaderField:@"Content-Type"];
        __weak Controls* weak = self;
        [[self.session dataTaskWithRequest:q completionHandler:^(NSData* answer, NSURLResponse* r, NSError* error) {
            const NSInteger status = [r isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse*)r).statusCode : 0;
            if (status >= 200 && status < 300) return;
            NSString* why = error ? @"juce-hotload did not answer"
                : answer.length ? [[NSString alloc] initWithData:answer encoding:NSUTF8StringEncoding] : @"it is too big";
            dispatch_async(dispatch_get_main_queue(), ^{
                Controls* me = weak;
                if (!me) return;
                me->panel_->say(std::string(name.UTF8String) + " was not loaded: " + (why.UTF8String ?: ""));
                [me.view redraw];
            });
        }] resume];
    }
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
