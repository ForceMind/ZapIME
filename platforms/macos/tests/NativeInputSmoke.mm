// SPDX-License-Identifier: GPL-3.0-only
// Ephemeral CI only: real TIS/InputMethodKit routing into our own Cocoa editor.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#include <unistd.h>
#include <vector>

static NSString *const ZapIMEInputSourceID = @"org.zapime.inputmethod.ZapIME.Hans";

static void Pump(NSTimeInterval seconds) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (end.timeIntervalSinceNow > 0) {
        NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
            untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]
            inMode:NSDefaultRunLoopMode dequeue:YES];
        if (event) [NSApp sendEvent:event];
        [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
}

static void Key(NSWindow *window, unsigned short code, NSString *text,
                NSEventModifierFlags modifiers = 0) {
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:modifiers timestamp:NSProcessInfo.processInfo.systemUptime
        windowNumber:window.windowNumber context:nil characters:text
        charactersIgnoringModifiers:text isARepeat:NO keyCode:code];
    // No global event injection or Accessibility permission: dispatch to this app only.
    [NSApp postEvent:event atStart:NO];
    Pump(0.3);
}

static BOOL Expect(NSTextView *editor, NSString *expected, const char *phase) {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:5];
    while (![editor.string isEqualToString:expected] && deadline.timeIntervalSinceNow > 0) Pump(0.1);
    BOOL ok = [editor.string isEqualToString:expected] && !editor.hasMarkedText;
    fprintf(stderr, "%s phase=%s length=%lu marked=%d\n", ok ? "PASS" : "FAIL",
        phase, (unsigned long)editor.string.length, editor.hasMarkedText);
    return ok;
}

static NSString *SourceID(TISInputSourceRef source) {
    return source ? (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID) : nil;
}

static NSString *CurrentSourceID() {
    TISInputSourceRef current = TISCopyCurrentKeyboardInputSource();
    NSString *identifier = SourceID(current);
    if (current) CFRelease(current);
    return identifier;
}

static TISInputSourceRef CopySource(NSString *identifier, bool includeDisabled) {
    if (!identifier.length) return nullptr;
    NSDictionary *filter = @{(__bridge NSString *)kTISPropertyInputSourceID:identifier};
    CFArrayRef sources = TISCreateInputSourceList((__bridge CFDictionaryRef)filter, includeDisabled);
    TISInputSourceRef source = nullptr;
    if (sources && CFArrayGetCount(sources) == 1)
        source = (TISInputSourceRef)CFRetain(CFArrayGetValueAtIndex(sources, 0));
    if (sources) CFRelease(sources);
    return source;
}

static bool IsDisabled(NSString *identifier) {
    TISInputSourceRef fresh = CopySource(identifier, true);
    bool restored = fresh && TISGetInputSourceProperty(fresh, kTISPropertyInputSourceIsEnabled) == kCFBooleanFalse;
    if (fresh) CFRelease(fresh);
    return restored;
}

static bool DisableAndVerify(TISInputSourceRef source) {
    NSString *identifier = SourceID(source);
    OSStatus status = IsDisabled(identifier) ? noErr : TISDisableInputSource(source);
    bool restored = IsDisabled(identifier);
    fprintf(stderr, "TIS cleanup disable status=%d disabledReadBack=%d\n", (int)status, restored);
    return status == noErr && restored;
}

struct SourceScope {
    TISInputSourceRef previous = TISCopyCurrentKeyboardInputSource();
    TISInputSourceRef source = nullptr;
    std::vector<TISInputSourceRef> enabled;
    ~SourceScope() {
        if (previous) CFRelease(previous);
        for (auto item : enabled) CFRelease(item);
        if (source) CFRelease(source);
    }
    bool RestoreSelection() const {
        NSString *identifier = SourceID(previous);
        if (!identifier) return false;
        if ([CurrentSourceID() isEqualToString:identifier]) return true;
        OSStatus status = TISSelectInputSource(previous);
        Pump(0.3);
        return status == noErr && [CurrentSourceID() isEqualToString:identifier];
    }
    bool Restore() const {
        bool restored = RestoreSelection();
        bool disabled = true;
        for (auto it = enabled.rbegin(); it != enabled.rend(); ++it)
            disabled = DisableAndVerify(*it) && disabled;
        bool current = [CurrentSourceID() isEqualToString:SourceID(previous)];
        fprintf(stderr, "TIS cleanup selectionRestored=%d inputsRestored=%d\n", restored && current, disabled);
        return restored && current && disabled;
    }
};

static TISInputSourceRef CopyBuiltinControl(NSString *original, bool allowEnable) {
    for (NSString *identifier in @[@"com.apple.keylayout.ABC", @"com.apple.keylayout.US", @"com.apple.keylayout.British"]) {
        if ([identifier isEqualToString:original]) continue;
        TISInputSourceRef source = CopySource(identifier, true);
        if (!source) continue;
        bool selectable = TISGetInputSourceProperty(source, kTISPropertyInputSourceIsSelectCapable) == kCFBooleanTrue;
        bool enabled = TISGetInputSourceProperty(source, kTISPropertyInputSourceIsEnabled) == kCFBooleanTrue;
        bool enableCapable = TISGetInputSourceProperty(source, kTISPropertyInputSourceIsEnableCapable) == kCFBooleanTrue;
        if (selectable && (enabled || (allowEnable && enableCapable))) return source;
        CFRelease(source);
    }
    return nullptr;
}

static bool BuiltinControl(SourceScope &selection, NSTextInputContext *context) {
    NSString *original = CurrentSourceID();
    if (![original isEqualToString:SourceID(selection.previous)]) return false;
    TISInputSourceRef source = CopyBuiltinControl(original, false);
    if (!source) source = CopyBuiltinControl(original, true);
    if (!source) {
        fprintf(stderr, "TIS builtin control unavailable: no distinct eligible Apple layout\n");
        return true;
    }
    NSString *identifier = SourceID(source);
    bool enabled = TISGetInputSourceProperty(source, kTISPropertyInputSourceIsEnabled) == kCFBooleanTrue;
    OSStatus enableStatus = enabled ? noErr : TISEnableInputSource(source);
    TISInputSourceRef fresh = CopySource(identifier, false);
    OSStatus selectStatus = enableStatus == noErr && fresh ? TISSelectInputSource(fresh) : paramErr;
    if (fresh) CFRelease(fresh);
    Pump(0.3);
    bool tis = [CurrentSourceID() isEqualToString:identifier];
    bool cocoa = [context.selectedKeyboardInputSource isEqualToString:identifier];
    bool restored = selection.RestoreSelection();
    bool enableRestored = enabled || DisableAndVerify(source);
    if (!enableRestored) selection.enabled.push_back((TISInputSourceRef)CFRetain(source));
    CFRelease(source);
    fprintf(stderr, "TIS builtin control source=%s initiallyEnabled=%d enableStatus=%d selectStatus=%d tis=%d cocoa=%d restored=%d enableRestored=%d\n",
        identifier.UTF8String, enabled, (int)enableStatus, (int)selectStatus, tis, cocoa, restored, enableRestored);
    return restored && enableRestored;
}

static bool CheckAppKitSelection(NSTextView *editor, NSWindow *window,
                                NSTextInputContext *context, NSString *identifier) {
    [context activate];
    if (!NSApp.isActive || !window.isKeyWindow || window.firstResponder != editor ||
        NSTextInputContext.currentInputContext != context ||
        ![context.keyboardInputSources containsObject:identifier]) {
        fprintf(stderr, "AppKit ZapIME selection not attempted: editor context not active or source unavailable\n");
        return false;
    }
    context.selectedKeyboardInputSource = identifier;
    Pump(0.3);
    NSString *tis = CurrentSourceID();
    NSString *cocoa = context.selectedKeyboardInputSource;
    bool focused = NSApp.isActive && window.isKeyWindow && window.firstResponder == editor &&
        NSTextInputContext.currentInputContext == context;
    fprintf(stderr, "AppKit ZapIME selection focused=%d tis=%s cocoa=%s\n",
        focused, tis.UTF8String ?: "none", cocoa.UTF8String ?: "none");
    return focused && [tis isEqualToString:identifier] && [cocoa isEqualToString:identifier];
}

static int Register(NSString *appPath, SourceScope &selection) {
    NSURL *url = [NSURL fileURLWithPath:appPath isDirectory:YES];
    OSStatus status = TISRegisterInputSource((__bridge CFURLRef)url);
    selection.source = CopySource(ZapIMEInputSourceID, true);
    fprintf(stderr, "TIS register pid=%d status=%d visibleInRegistrar=%d\n",
        (int)getpid(), (int)status, selection.source != nullptr);
    return status == noErr && selection.source ? 0 : 1;
}

static int Run(NSString *appPath, SourceScope &selection) {
    NSURL *url = [NSURL fileURLWithPath:appPath isDirectory:YES];
    NSString *identifier = ZapIMEInputSourceID;
    selection.source = CopySource(identifier, true);
    fprintf(stderr, "TIS editor pid=%d visibleBeforeAnyRegistration=%d\n", (int)getpid(), selection.source != nullptr);
    if (!selection.source) {
        fprintf(stderr, "BLOCKED: source absent in the independent editor process\n");
        return 78;
    }
    OSStatus status = noErr;
    // A keyboard mode also needs its containing input method enabled.
    NSDictionary *bundleFilter = @{(__bridge NSString *)kTISPropertyBundleID:@"org.zapime.inputmethod.ZapIME"};
    CFArrayRef related = TISCreateInputSourceList((__bridge CFDictionaryRef)bundleFilter, true);
    for (CFIndex i=0; related && i<CFArrayGetCount(related); ++i) {
        auto item = (TISInputSourceRef)CFArrayGetValueAtIndex(related,i);
        CFTypeRef name = TISGetInputSourceProperty(item,kTISPropertyInputSourceID);
        BOOL capable = TISGetInputSourceProperty(item,kTISPropertyInputSourceIsEnableCapable) == kCFBooleanTrue;
        BOOL enabled = TISGetInputSourceProperty(item,kTISPropertyInputSourceIsEnabled) == kCFBooleanTrue;
        BOOL selectable = TISGetInputSourceProperty(item,kTISPropertyInputSourceIsSelectCapable) == kCFBooleanTrue;
        fprintf(stderr,"TIS source=%s enableCapable=%d enabled=%d selectable=%d\n",
            [(__bridge NSString *)name UTF8String],capable,enabled,selectable);
        if (capable && !enabled) {
            selection.enabled.push_back((TISInputSourceRef)CFRetain(item));
            status = TISEnableInputSource(item);
            fprintf(stderr,"TIS enable status=%d\n",(int)status);
        }
    }
    if (related) CFRelease(related);
    // Apple's TIS contract requires the parent to be enabled before its mode.
    // Re-enable the mode even if its old default-state snapshot said enabled.
    status = TISEnableInputSource(selection.source);
    fprintf(stderr,"TIS mode enable after parent status=%d\n",(int)status);
    if (status != noErr) return 1;
    NSWorkspaceOpenConfiguration *launch = [NSWorkspaceOpenConfiguration configuration];
    launch.activates = NO;
    __block BOOL launched = NO;
    __block BOOL launchFailed = NO;
    __block NSRunningApplication *inputMethodApp = nil;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:url configuration:launch
        completionHandler:^(NSRunningApplication *app, NSError *error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                inputMethodApp = app;
                launchFailed = app == nil || error != nil;
                fprintf(stderr,"IMK launch success=%d error=%ld\n",!launchFailed,(long)error.code);
                launched = YES;
            });
        }];
    NSDate *launchDeadline = [NSDate dateWithTimeIntervalSinceNow:5];
    while (!launched && launchDeadline.timeIntervalSinceNow > 0) Pump(0.1);
    if (!launched || launchFailed) return 1;
    Pump(1);

    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    NSWindow *window = [[NSWindow alloc] initWithContentRect:NSMakeRect(100,100,640,320)
        styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
    window.title = @"ZapIME synthetic input probe";
    window.releasedWhenClosed = NO;
    NSTextView *editor = [[NSTextView alloc] initWithFrame:window.contentView.bounds];
    editor.richText = NO;
    [window.contentView addSubview:editor];
    [window makeKeyAndOrderFront:nil];
    [window makeFirstResponder:editor];
    [NSApp activateIgnoringOtherApps:YES];
    Pump(1);
    if (!NSApp.isActive || !window.isKeyWindow || window.firstResponder != editor) {
        fprintf(stderr, "BLOCKED: runner has no active GUI editor session\n");
        return 78;
    }
    NSTextInputContext *context = editor.inputContext;
    if (!context || !BuiltinControl(selection, context)) {
        fprintf(stderr, "BLOCKED: built-in control did not return to original input source\n");
        return 78;
    }
    if (!window.isKeyWindow || window.firstResponder != editor) {
        fprintf(stderr, "BLOCKED: editor focus lost before ZapIME selection\n");
        return 78;
    }
    NSString *beforeTIS = CurrentSourceID();
    NSString *beforeCocoa = context.selectedKeyboardInputSource;
    bool cocoaAvailable = [context.keyboardInputSources containsObject:identifier];
    TISInputSourceRef fresh = CopySource(identifier, false);
    bool available = fresh != nullptr;
    bool selectable = fresh && TISGetInputSourceProperty(fresh, kTISPropertyInputSourceIsSelectCapable) == kCFBooleanTrue;
    bool expectedApp = [inputMethodApp.bundleIdentifier isEqualToString:@"org.zapime.inputmethod.ZapIME"] &&
        [inputMethodApp.bundleURL.path.stringByResolvingSymlinksInPath isEqualToString:url.path.stringByResolvingSymlinksInPath];
    fprintf(stderr, "IMK before selection pid=%d expectedBundle=%d terminated=%d\n",
        (int)inputMethodApp.processIdentifier, expectedApp, [inputMethodApp isTerminated]);
    status = selectable ? TISSelectInputSource(fresh) : paramErr;
    if (fresh) CFRelease(fresh);
    Pump(0.3);
    NSString *afterTIS = CurrentSourceID();
    NSString *afterCocoa = context.selectedKeyboardInputSource;
    fprintf(stderr, "IMK after selection pid=%d terminated=%d\n",
        (int)inputMethodApp.processIdentifier, [inputMethodApp isTerminated]);
    fprintf(stderr, "TIS ZapIME enabledList=%d selectable=%d cocoaAvailable=%d status=%d beforeTIS=%s beforeCocoa=%s afterTIS=%s afterCocoa=%s\n",
        available, selectable, cocoaAvailable, (int)status, beforeTIS.UTF8String ?: "none",
        beforeCocoa.UTF8String ?: "none", afterTIS.UTF8String ?: "none", afterCocoa.UTF8String ?: "none");
    bool tisSelected = status == noErr && [afterTIS isEqualToString:identifier] &&
        [afterCocoa isEqualToString:identifier];
    if (!tisSelected) {
        fprintf(stderr, "BLOCKED: ZapIME selection did not reach both TIS and the focused editor\n");
        bool unchanged = [afterTIS isEqualToString:beforeTIS] && [afterCocoa isEqualToString:beforeCocoa];
        if (status != paramErr || !selectable || !cocoaAvailable || !unchanged ||
            !CheckAppKitSelection(editor, window, context, identifier)) return 78;
    }
    Key(window,45,@"n"); Key(window,34,@"i"); Key(window,4,@"h");
    Key(window,0,@"a"); Key(window,31,@"o");
    if (!editor.hasMarkedText) {
        fprintf(stderr, "FAIL phase=pinyin-marked-text\n");
        return 1;
    }
    fprintf(stderr, "PASS phase=pinyin-marked-text\n");
    Key(window,49,@" ");
    if (!Expect(editor,@"你好","pinyin-commit")) return 1;
    Key(window,49,@" ",NSEventModifierFlagShift);
    Key(window,12,@"q"); Key(window,13,@"w"); Key(window,14,@"e");
    if (!Expect(editor,@"你好qwe","english-passthrough")) return 1;
    Key(window,51,@"\x7f");
    if (!Expect(editor,@"你好qw","editor-backspace")) return 1;
    fprintf(stderr, "PASS real InputMethodKit Cocoa text insertion (synthetic events), selection=%s\n",
        tisSelected ? "TIS" : "AppKit");
    [window close];
    return tisSelected ? 0 : 78;
}

static bool DedicatedRunner() {
    NSDictionary<NSString *, NSString *> *env = NSProcessInfo.processInfo.environment;
    if (![env[@"GITHUB_ACTIONS"] isEqualToString:@"true"] ||
        ![env[@"RUNNER_ENVIRONMENT"] isEqualToString:@"github-hosted"]) return false;
    NSCharacterSet *nonDigits = [[NSCharacterSet characterSetWithCharactersInString:@"0123456789"] invertedSet];
    for (NSString *key in @[@"GITHUB_RUN_ID", @"GITHUB_RUN_ATTEMPT"]) {
        NSString *value = env[key];
        if (!value.length || [value rangeOfCharacterFromSet:nonDigits].location != NSNotFound) return false;
    }
    return true;
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc != 3 || !DedicatedRunner()) return 78;
        NSString *phase = [NSString stringWithUTF8String:argv[1]];
        NSString *appPath = [NSString stringWithUTF8String:argv[2]];
        bool registerOnly = [phase isEqualToString:@"--register-only"];
        if (!appPath.length || (!registerOnly && ![phase isEqualToString:@"--editor"])) return 78;
        [NSApplication sharedApplication];
        [NSApp finishLaunching];
        SourceScope selection;
        if (!SourceID(selection.previous)) return 78;
        int result = registerOnly ? Register(appPath, selection) : Run(appPath, selection);
        return selection.Restore() ? result : 1;
    }
}
