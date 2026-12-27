#pragma once
#import <Foundation/Foundation.h>
static inline NSString *myss_ui(NSString *zh, NSString *hant, NSString *en) {
    NSString *language = [NSUserDefaults.standardUserDefaults stringForKey:@"MySs.language"];
    return [language isEqual:@"En"] ? en : [language isEqual:@"ZhHant"] ? hant : zh;
}
