#include "apps/desktop/mac_microphone_status.hpp"
#ifdef __APPLE__
#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>

namespace desktop::mac_rack_device {
ExistingMicStatus readExistingMicrophoneStatus() noexcept {
    @autoreleasepool {
        const id usage=[[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSMicrophoneUsageDescription"];
        const bool declared=[usage isKindOfClass:[NSString class]] &&
            [[(NSString*)usage stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] length]>0;
        switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio]) {
            case AVAuthorizationStatusNotDetermined: return {SystemMicPermission::undetermined,declared};
            case AVAuthorizationStatusRestricted: return {SystemMicPermission::restricted,declared};
            case AVAuthorizationStatusDenied: return {SystemMicPermission::denied,declared};
            case AVAuthorizationStatusAuthorized: return {SystemMicPermission::authorized,declared};
            default: return {SystemMicPermission::unknown,declared};
        }
    }
}
}
#endif
