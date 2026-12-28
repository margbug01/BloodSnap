#pragma once
#import "ui_language.h"
static NSString *const bloodsnap_release_page=@"https://github.com/margbug01/BloodSnap/releases/latest";
static void bloodsnap_notice_for(NSString *message, uint32_t ms) {
    NSData *body=[message dataUsingEncoding:NSUTF8StringEncoding];
    bloodsnap_mac_show_toast(BLOODSNAP_TOAST_TITLE(""),body.bytes,body.length,ms);
}
static void bloodsnap_notice(NSString *message) { bloodsnap_notice_for(message,3200); }
// The release page redirects to /releases/tag/v1.2.3.
static NSString *bloodsnap_release_version(NSURL *url) {
    if (![url.scheme isEqual:@"https"] || ![url.host isEqual:@"github.com"] || ![url.path containsString:@"/releases/tag/v"]) return nil;
    NSString *version=[url.lastPathComponent substringFromIndex:1];
    return [version rangeOfString:@"^[0-9]{1,5}(\\.[0-9]{1,5}){2}$" options:NSRegularExpressionSearch].location==0 ? version : nil;
}
static void bloodsnap_show_update(NSString *latest, NSString *local) {
    if (!latest || !local) { bloodsnap_notice(bloodsnap_ui(@"检查更新失败，请检查网络后重试",@"檢查更新失敗，請檢查網路後重試",@"Could not check for updates")); return; }
    if ([latest compare:local options:NSNumericSearch]!=NSOrderedDescending) {
        bloodsnap_notice([bloodsnap_ui(@"已是最新版本 ",@"已是最新版本 ",@"Up to date · ") stringByAppendingString:local]); return;
    }
    NSAlert *alert=[NSAlert new];
    alert.messageText=[bloodsnap_ui(@"发现新版本 ",@"發現新版本 ",@"Update available · ") stringByAppendingString:latest];
    alert.informativeText=[NSString stringWithFormat:bloodsnap_ui(@"当前版本是 %@。下载后替换原来的应用即可，设置会保留。",@"目前版本是 %@。下載後取代原本的 App 即可，設定會保留。",@"You have %@. Download it and replace the app. Your settings stay."),local];
    [alert addButtonWithTitle:bloodsnap_ui(@"前往下载",@"前往下載",@"Download")];
    [alert addButtonWithTitle:bloodsnap_ui(@"以后再说",@"以後再說",@"Later")];
    [NSApp activateIgnoringOtherApps:YES];
    if ([alert runModal]==NSAlertFirstButtonReturn && ![NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:bloodsnap_release_page]])
        bloodsnap_notice(bloodsnap_ui(@"无法打开 GitHub 发布页",@"無法開啟 GitHub 發布頁",@"Could not open GitHub Releases"));
}
// Runs only when asked. Sends no account, device or usage data.
static void bloodsnap_check_update(void) {
    static BOOL checking;
    if (checking) return;
    checking=YES;
    // Stay until the result replaces it, at most the request timeout.
    bloodsnap_notice_for(bloodsnap_ui(@"正在检查更新…",@"正在檢查更新…",@"Checking for updates…"),12000);
    NSMutableURLRequest *request=[NSMutableURLRequest requestWithURL:[NSURL URLWithString:bloodsnap_release_page] cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:10];
    request.HTTPMethod=@"HEAD";
    NSURLSession *session=[NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration];
    [[session dataTaskWithRequest:request completionHandler:^(__unused NSData *data, NSURLResponse *response, NSError *error) {
        NSString *latest=error ? nil : bloodsnap_release_version(response.URL);
        dispatch_async(dispatch_get_main_queue(), ^{
            bloodsnap_show_update(latest,[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
            checking=NO;
        });
    }] resume];
    [session finishTasksAndInvalidate];
}
