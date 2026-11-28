#pragma once
#import <Cocoa/Cocoa.h>

@interface SnowSettingsController : NSObject
+ (instancetype)shared;
- (void)show;
- (void)rebuild;  // language or permission change
@end
