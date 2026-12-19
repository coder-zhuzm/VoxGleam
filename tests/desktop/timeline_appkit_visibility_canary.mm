// SPDX-License-Identifier: MIT
// Standalone AppKit notification canary. Never links or launches VoxGleam,
// JUCE, CoreAudio, or any device APIs. Needs a disposable GUI session.
#import <AppKit/AppKit.h>
#include "apps/timeline-audition-preview/mac_visibility_native.hpp"
#include <cstdio>
#include <cstdlib>

namespace preview=voxgleam::desktop::timeline_audition_preview;
namespace {
unsigned checks{};
void expect(bool yes,const char* label) {
    ++checks;
    if(!yes){std::fprintf(stderr,"FAIL AppKit visibility: %s\n",label);std::exit(1);}
}
}

int main() {
    @autoreleasepool {
        auto* app=[NSApplication sharedApplication];
        if(!app || ![NSThread isMainThread] || [app isHidden])return 77;
        [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
        auto* target=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,40,40)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        auto* other=[[NSWindow alloc] initWithContentRect:NSMakeRect(50,0,40,40)
            styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        if(!target || !other)return 77;
        [target setReleasedWhenClosed:NO];[other setReleasedWhenClosed:NO];
        [target orderFront:nil];[other orderFront:nil];
        if(![target isVisible] || ![other isVisible])return 77;
        auto* center=[NSNotificationCenter defaultCenter];
        unsigned denied{};
        auto bind=[&] {
            auto exact=std::make_shared<preview::VisibilityFence>([&]{++denied;});
            return preview::watchNativeVisibility((__bridge void*)[target contentView],std::move(exact));
        };
        auto observed=bind();
        expect(bool(observed),"bind to exact still-visible AppKit window");
        [center postNotificationName:NSWindowWillMiniaturizeNotification object:other];
        [center postNotificationName:NSWindowWillCloseNotification object:other];
        [center postNotificationName:NSWindowDidResignKeyNotification object:target];
        [center postNotificationName:NSWindowWillBeginSheetNotification object:target];
        [center postNotificationName:NSWindowDidChangeOcclusionStateNotification object:target];
        [center postNotificationName:NSApplicationWillHideNotification object:other];
        expect(denied==0,"unrelated window, focus, sheet, and visible occlusion are not hide");
        [center postNotificationName:NSWindowWillMiniaturizeNotification object:target];
        expect(denied==1,"exact native miniaturize synchronously consumed");
        [center postNotificationName:NSApplicationWillHideNotification object:app];
        expect(denied==1,"same visit not re-consumed by another hide event");
        observed.reset();
        observed=bind();expect(bool(observed),"new visitor binds independently");
        [center postNotificationName:NSApplicationWillHideNotification object:app];
        expect(denied==2,"exact app WillHide synchronously consumed");
        observed.reset();
        observed=bind();expect(bool(observed),"independent third visitor");
        observed.reset();
        [center postNotificationName:NSWindowWillMiniaturizeNotification object:target];
        expect(denied==2,"detached observer cannot affect a later visit");
        [other orderOut:nil];[target orderOut:nil];
        std::printf("PASS %u AppKit visibility canary checks\n",checks);
        return 0;
    }
}
