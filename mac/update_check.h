#pragma once
#import "ui_language.h"
static void myss_notice(NSString *message) {
    NSData *body=[message dataUsingEncoding:NSUTF8StringEncoding];
    myss_mac_show_toast((const uint8_t *)"MySs",4,body.bytes,body.length,3200);
}
static BOOL myss_valid_feed(NSString *s) {
    NSURL *u=[NSURL URLWithString:s];
    return [u.scheme.lowercaseString isEqual:@"https"] && u.host.length && !u.user && !u.password && !u.query && !u.fragment;
}
static NSString *myss_version(NSDictionary *release) {
    if (![release isKindOfClass:NSDictionary.class]) return nil;
    NSString *v=release[@"tag_name"] ?: release[@"version"];
    if (![v isKindOfClass:NSString.class] || v.length>32 || !v.length) return nil;
    if ([v hasPrefix:@"v"]) v=[v substringFromIndex:1];
    return [v rangeOfString:@"^[0-9]+(\\.[0-9]+){2}$" options:NSRegularExpressionSearch].length==v.length && v.length ? v : nil;
}
static void myss_check_update(void) {
    static NSURLSessionDownloadTask *pending;
    if (pending) return;
    NSString *url=[NSUserDefaults.standardUserDefaults stringForKey:@"MySs.releaseFeed"] ?: @"";
    if (!url.length) {
        // A private release page can use the browser's GitHub login. The app
        // never needs credentials and does not fetch assets in the background.
        if (![NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"https://github.com/margbug01/MySs/releases/latest"]])
            myss_notice(myss_ui(@"无法打开 GitHub 发布页",@"無法開啟 GitHub 發布頁",@"Could not open GitHub Releases"));
        return;
    }
    if (!myss_valid_feed(url)) {
        myss_notice(myss_ui(@"请先在设置的服务页填写 MySs 发布地址",@"請先在設定的服務頁填寫 MySs 發布位址",@"Set the MySs release feed in Services first"));
        return;
    }
    NSURLRequest *request=[NSURLRequest requestWithURL:[NSURL URLWithString:url] cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:10];
    NSURLSessionConfiguration *cfg=NSURLSessionConfiguration.ephemeralSessionConfiguration;
    cfg.timeoutIntervalForResource=12;
    NSURLSession *session=[NSURLSession sessionWithConfiguration:cfg];
    pending=[session downloadTaskWithRequest:request completionHandler:^(NSURL *file, NSURLResponse *response, NSError *error){
        NSString *version=nil;
        if (!error && [response isKindOfClass:NSHTTPURLResponse.class] && [(NSHTTPURLResponse *)response statusCode]==200 && [response.URL.scheme isEqual:@"https"] && file.isFileURL) {
            NSFileHandle *handle=[NSFileHandle fileHandleForReadingFromURL:file error:nil];
            NSData *data=[handle readDataUpToLength:1048577 error:nil];
            [handle closeAndReturnError:nil];
            if (data.length && data.length<=1048576) version=myss_version([NSJSONSerialization JSONObjectWithData:data options:0 error:nil]);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            pending=nil;
            NSString *local=[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
            if (!version || !local) myss_notice(myss_ui(@"无法获取版本，请检查发布地址和网络",@"無法取得版本，請檢查發布位址和網路",@"Could not read release information"));
            else if ([version compare:local options:NSNumericSearch]==NSOrderedDescending) myss_notice([myss_ui(@"发现新版本 ",@"發現新版本 ",@"Update available · ") stringByAppendingString:version]);
            else myss_notice(myss_ui(@"已是最新版本",@"已是最新版本",@"Up to date"));
        });
    }];
    [pending resume];
    [session finishTasksAndInvalidate];
}
