#pragma once
#import <Foundation/Foundation.h>
static inline NSString *bloodsnap_ui(NSString *zh, NSString *hant, NSString *en) {
    NSString *language = [NSUserDefaults.standardUserDefaults stringForKey:@"BloodSnap.language"];
    return [language isEqual:@"En"] ? en : [language isEqual:@"ZhHant"] ? hant : zh;
}
