#pragma once
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

@interface MyssTextLine : NSObject
@property(nonatomic,copy) NSString *text;
@property(nonatomic,strong) NSMutableDictionary<NSNumber *,NSNumber *> *wordEdges; // UTF-16 offset → normalized image x.
@property(nonatomic) CGRect box; // Vision normalized coordinates, bottom-left origin.
@end

void myss_read_pin_lines(CGImageRef image, void (^completion)(NSArray<MyssTextLine *> *lines));
void myss_read_lines(CGImageRef image, void (^completion)(NSArray<MyssTextLine *> *lines));
