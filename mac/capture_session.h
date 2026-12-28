#pragma once
#import <AppKit/AppKit.h>

@interface BloodSnapFrozenDisplay : NSObject
@property CGDirectDisplayID displayID;
@property double scale;
@property int32_t colorSpace;
@property int32_t status;
@property (strong) id image;
@end

int32_t bloodsnap_begin_frozen_displays(NSArray<BloodSnapFrozenDisplay *> *displays,
                                   NSArray<NSValue *> *windows,
                                   NSDictionary<NSValue *, NSNumber *> *owners,
                                   const uint8_t *lang, uint64_t length);
int32_t bloodsnap_mac_capture_display_cgimage(uint32_t displayID, void **image, double *scale, int32_t *colorSpace);
bool bloodsnap_apply_rgba_effect(CGContextRef ctx, int kind, CGRect rect, double scale, double strength);
void bloodsnap_repeat_last_capture(void);
BOOL bloodsnap_has_click_through_pins(void);
void bloodsnap_restore_pin_interaction(void);
void bloodsnap_set_capture_action(uint32_t action);
