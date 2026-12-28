#pragma once
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

@interface BloodSnapTextLine : NSObject
@property(nonatomic,copy) NSString *text;
@property(nonatomic,strong) NSMutableDictionary<NSNumber *,NSNumber *> *wordEdges; // UTF-16 offset → normalized image x.
@property(nonatomic) CGRect box; // Vision normalized coordinates, bottom-left origin.
@end

void bloodsnap_read_pin_lines(CGImageRef image, void (^completion)(NSArray<BloodSnapTextLine *> *lines));
void bloodsnap_read_lines(CGImageRef image, void (^completion)(NSArray<BloodSnapTextLine *> *lines));
