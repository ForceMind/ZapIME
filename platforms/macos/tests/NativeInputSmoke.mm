// SPDX-License-Identifier: GPL-3.0-only
// Ephemeral CI only: real TIS/InputMethodKit routing into our own Cocoa editor.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#include <unistd.h>
#include <vector>

static NSString *const ZapIMEBundleID = @"org.zapime.inputmethod.ZapIME";
static NSString *const ZapIMEInputSourceID = @"org.zapime.inputmethod.ZapIME.Hans";
static constexpr int ParentEnablementMissing = 79;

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

static int EnabledState(TISInputSourceRef source) {
    CFTypeRef value = source ? TISGetInputSourceProperty(source, kTISPropertyInputSourceIsEnabled) : nullptr;
    if (value == kCFBooleanTrue) return 1;
    if (value == kCFBooleanFalse) return 0;
    return -1;
}

static int ReadEnabled(NSString *identifier) {
    TISInputSourceRef source = CopySource(identifier, true);
    int state = EnabledState(source);
    if (source) CFRelease(source);
    return state;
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
    int parentEnabled = ReadEnabled(ZapIMEBundleID);
    int modeEnabled = EnabledState(selection.source);
    fprintf(stderr, "TIS editor pid=%d parentEnabled=%d modeEnabled=%d beforeAnyMutation=1\n",
        (int)getpid(), parentEnabled, modeEnabled);
    if (parentEnabled != 1 || modeEnabled != 1) {
        fprintf(stderr, "BLOCKED: independent editor did not read both ZapIME sources enabled\n");
        return parentEnabled == 0 && modeEnabled == 1 ? ParentEnablementMissing : 78;
    }
    OSStatus status = noErr;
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
    bool expectedApp = [inputMethodApp.bundleIdentifier isEqualToString:ZapIMEBundleID] &&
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

static int LaunchProbe(NSArray<NSString *> *arguments) {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = NSBundle.mainBundle.executableURL;
    task.arguments = arguments;
    NSError *error = nil;
    if (![task launchAndReturnError:&error]) {
        fprintf(stderr, "FAIL probe child launch error=%ld\n", (long)error.code);
        return 1;
    }
    [task waitUntilExit];
    return task.terminationReason == NSTaskTerminationReasonExit ? task.terminationStatus : 1;
}

static int EnableRegisteredSources() {
    TISInputSourceRef parent = CopySource(ZapIMEBundleID, true);
    TISInputSourceRef mode = CopySource(ZapIMEInputSourceID, true);
    int parentBefore = EnabledState(parent), modeBefore = EnabledState(mode);
    OSStatus parentStatus = paramErr, modeStatus = paramErr;
    if (parentBefore >= 0 && modeBefore >= 0) {
        parentStatus = parentBefore ? noErr : TISEnableInputSource(parent);
        if (parentStatus == noErr) modeStatus = TISEnableInputSource(mode);
    }
    fprintf(stderr, "TIS settled enable pid=%d parentBefore=%d modeBefore=%d parentEnable=%d modeEnable=%d\n",
        (int)getpid(), parentBefore, modeBefore, (int)parentStatus, (int)modeStatus);
    if (mode) CFRelease(mode);
    if (parent) CFRelease(parent);
    return parentStatus == noErr && modeStatus == noErr ? 0 : 78;
}

static int PrepareAndRun(NSString *appPath, SourceScope &selection) {
    if (Register(appPath, selection) != 0) return 1;
    TISInputSourceRef parent = CopySource(ZapIMEBundleID, true);
    int parentBefore = EnabledState(parent);
    int modeBefore = EnabledState(selection.source);
    if (parentBefore < 0 || modeBefore < 0) {
        if (parent) CFRelease(parent);
        fprintf(stderr, "BLOCKED: original enabled states unavailable\n");
        return 78;
    }
    OSStatus parentStatus = parentBefore ? noErr : TISEnableInputSource(parent);
    OSStatus modeStatus = parentStatus == noErr ? TISEnableInputSource(selection.source) : paramErr;
    fprintf(stderr, "TIS prepare pid=%d parentBefore=%d modeBefore=%d parentEnable=%d modeEnable=%d\n",
        (int)getpid(), parentBefore, modeBefore, (int)parentStatus, (int)modeStatus);
    int result = parentStatus == noErr && modeStatus == noErr ? LaunchProbe(@[@"--editor", appPath]) : 78;
    if (result == ParentEnablementMissing) {
        // A fresh process saw the mode enabled but the parent still disabled.
        // Allow the install rescan to settle and confirm enablement once more.
        [NSThread sleepForTimeInterval:5.0];
        result = LaunchProbe(@[@"--enable-registered"]);
        if (result == 0) result = LaunchProbe(@[@"--editor", appPath]);
    }

    // Issue restoration calls without assuming this process sees its own mutations.
    OSStatus sourceRestored = TISSelectInputSource(selection.previous);
    OSStatus modeRestored = modeBefore ? noErr : TISDisableInputSource(selection.source);
    OSStatus parentRestored = parentBefore ? noErr : TISDisableInputSource(parent);
    CFRelease(parent);
    fprintf(stderr, "TIS prepare cleanup select=%d mode=%d parent=%d\n",
        (int)sourceRestored, (int)modeRestored, (int)parentRestored);
    int verified = LaunchProbe(@[@"--verify-restoration", SourceID(selection.previous),
        [NSString stringWithFormat:@"%d", parentBefore], [NSString stringWithFormat:@"%d", modeBefore]]);
    return verified == 0 ? result : 1;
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
        if (argc < 2 || !DedicatedRunner()) return 78;
        NSString *phase = [NSString stringWithUTF8String:argv[1]];
        if ([phase isEqualToString:@"--enable-registered"] && argc == 2) {
            [NSApplication sharedApplication];
            [NSApp finishLaunching];
            return EnableRegisteredSources();
        }
        if ([phase isEqualToString:@"--verify-restoration"] && argc == 5) {
            bool source = [CurrentSourceID() isEqualToString:[NSString stringWithUTF8String:argv[2]]];
            int parent = ReadEnabled(ZapIMEBundleID), mode = ReadEnabled(ZapIMEInputSourceID);
            bool restored = parent == [[NSString stringWithUTF8String:argv[3]] intValue] &&
                mode == [[NSString stringWithUTF8String:argv[4]] intValue];
            fprintf(stderr, "TIS fresh cleanup pid=%d selectionRestored=%d parentEnabled=%d modeEnabled=%d inputsRestored=%d\n",
                (int)getpid(), source, parent, mode, restored);
            return source && restored ? 0 : 1;
        }
        if (argc != 3) return 78;
        NSString *appPath = [NSString stringWithUTF8String:argv[2]];
        bool prepare = [phase isEqualToString:@"--prepare"];
        if (!appPath.length || (!prepare && ![phase isEqualToString:@"--editor"])) return 78;
        [NSApplication sharedApplication];
        [NSApp finishLaunching];
        SourceScope selection;
        if (!SourceID(selection.previous)) return 78;
        if (prepare) return PrepareAndRun(appPath, selection);
        int result = Run(appPath, selection);
        return selection.Restore() ? result : 1;
    }
}
