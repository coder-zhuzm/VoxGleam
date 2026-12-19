// SPDX-License-Identifier: MIT
#import <AppKit/AppKit.h>
#include "apps/timeline-audition-preview/mac_visibility_native.hpp"

namespace voxgleam::desktop::timeline_audition_preview {
namespace {
class Observer final:public NativeVisibility {
public:
    bool bind(NSWindow* window,const std::shared_ptr<VisibilityFence>& exact) {
        if(!window || ![window isVisible] || [window isMiniaturized] || !NSApp || [NSApp isHidden] || !exact)return false;
        centre_=[NSNotificationCenter defaultCenter];
        tokens_=[[NSMutableArray alloc] initWithCapacity:4];
        if(!centre_ || !tokens_)return false;
        const auto fence=exact;
        const auto stop=^(NSNotification*) {fence->willHide();};
        if(!add(NSWindowWillMiniaturizeNotification,window,stop) ||
           !add(NSWindowWillCloseNotification,window,stop) ||
           !add(NSApplicationWillHideNotification,NSApp,stop))return false;
        __weak NSWindow* watched=window;
        // Window ordering can also be changed natively. Do not retire on
        // ordinary occlusion, focus loss, a menu, sheet or chooser dialog.
        return add(NSWindowDidChangeOcclusionStateNotification,window,^(NSNotification*) {
            NSWindow* same=watched;
            if(!same || ![same isVisible] || [same isMiniaturized] || [NSApp isHidden])fence->willHide();
        });
    }
    ~Observer() override {
        for(id token in tokens_)[centre_ removeObserver:token];
    }
private:
    bool add(NSNotificationName name,id object,void (^block)(NSNotification*)) {
        if(!object)return false;
        id token=[centre_ addObserverForName:name object:object queue:nil usingBlock:block];
        if(!token)return false;
        [tokens_ addObject:token];return true;
    }
    NSNotificationCenter* centre_{};
    NSMutableArray* tokens_{};
};
}

std::unique_ptr<NativeVisibility> watchNativeVisibility(void* juceView,
                              std::shared_ptr<VisibilityFence> fence) noexcept try {
    if(!juceView || ![NSThread isMainThread])return {};
    // Pinned JUCE's NSViewComponentPeer::getNativeHandle() returns NSView*.
    NSView* view=(__bridge NSView*)juceView;
    auto observer=std::make_unique<Observer>();
    return observer->bind([view window],fence)?std::move(observer):std::unique_ptr<NativeVisibility>{};
} catch(...) {return {};}
}
