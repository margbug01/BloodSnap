#pragma once
#import "ui_language.h"
#import <CommonCrypto/CommonDigest.h>
#import <Security/Security.h>
static void bloodsnap_discard_toast_on_main(void);
static NSString *const bloodsnap_releases=@"https://github.com/margbug01/BloodSnap/releases/";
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
// `sums` is a SHA256SUMS file. NO unless it lists `name` with the digest of `data`.
static BOOL bloodsnap_checksum_matches(NSData *sums, NSString *name, NSData *data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes,(CC_LONG)data.length,digest);
    NSMutableString *line=[NSMutableString string];
    for (size_t i=0;i<sizeof digest;i++) [line appendFormat:@"%02x",digest[i]];
    [line appendFormat:@"  %@",name];
    NSString *text=[[NSString alloc] initWithData:sums encoding:NSUTF8StringEncoding];
    return [[text componentsSeparatedByString:@"\n"] containsObject:line];
}
// Only a build signed like the running one may replace it. This also keeps the screen recording permission.
static BOOL bloodsnap_same_signer(NSURL *app) {
    SecCodeRef running=NULL; SecStaticCodeRef installed=NULL, candidate=NULL; SecRequirementRef requirement=NULL;
    BOOL ok=SecCodeCopySelf(kSecCSDefaultFlags,&running)==errSecSuccess
        && SecCodeCopyStaticCode(running,kSecCSDefaultFlags,&installed)==errSecSuccess
        && SecCodeCopyDesignatedRequirement(installed,kSecCSDefaultFlags,&requirement)==errSecSuccess
        && SecStaticCodeCreateWithPath((__bridge CFURLRef)app,kSecCSDefaultFlags,&candidate)==errSecSuccess
        && SecStaticCodeCheckValidity(candidate,kSecCSCheckAllArchitectures|kSecCSCheckNestedCode|kSecCSStrictValidate,requirement)==errSecSuccess;
    if (running) CFRelease(running);
    if (installed) CFRelease(installed);
    if (candidate) CFRelease(candidate);
    if (requirement) CFRelease(requirement);
    return ok;
}
// Blocks. Nil on any error or a status other than 200.
static NSData *bloodsnap_fetch(NSURLSession *session, NSString *address, NSString *method, NSURL **final) {
    NSMutableURLRequest *request=[NSMutableURLRequest requestWithURL:[NSURL URLWithString:address] cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:15];
    request.HTTPMethod=method;
    __block NSData *body=nil; __block NSURL *landed=nil;
    dispatch_semaphore_t done=dispatch_semaphore_create(0);
    [[session dataTaskWithRequest:request completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        if (!error && [response isKindOfClass:NSHTTPURLResponse.class] && [(NSHTTPURLResponse *)response statusCode]==200) { body=data ?: NSData.data; landed=response.URL; }
        dispatch_semaphore_signal(done);
    }] resume];
    dispatch_semaphore_wait(done,DISPATCH_TIME_FOREVER);
    if (final) *final=landed;
    return body;
}
// Returns the unpacked and verified app, inside a temporary folder on the volume of `bundle`.
static NSURL *bloodsnap_download_update(NSURLSession *session, NSString *version, NSURL *folder) {
#if __arm64__
    NSString *name=[NSString stringWithFormat:@"BloodSnap-%@-arm64.zip",version];
#else
    NSString *name=[NSString stringWithFormat:@"BloodSnap-%@-x86_64.zip",version];
#endif
    NSString *base=[bloodsnap_releases stringByAppendingFormat:@"download/v%@/",version];
    NSData *sums=bloodsnap_fetch(session,[base stringByAppendingString:@"SHA256SUMS"],@"GET",NULL);
    NSData *data=sums ? bloodsnap_fetch(session,[base stringByAppendingString:name],@"GET",NULL) : nil;
    NSURL *archive=[folder URLByAppendingPathComponent:name], *app=[folder URLByAppendingPathComponent:@"BloodSnap.app"];
    if (!data || !bloodsnap_checksum_matches(sums,name,data) || ![data writeToURL:archive atomically:NO]) return nil;
    NSTask *unzip=[NSTask new];
    unzip.executableURL=[NSURL fileURLWithPath:@"/usr/bin/ditto"];
    unzip.arguments=@[@"-x",@"-k",archive.path,folder.path];
    if (![unzip launchAndReturnError:nil]) return nil;
    [unzip waitUntilExit];
    NSDictionary *info=[NSDictionary dictionaryWithContentsOfURL:[app URLByAppendingPathComponent:@"Contents/Info.plist"] error:nil];
    return unzip.terminationStatus==0 && [info[@"CFBundleShortVersionString"] isEqual:version] && bloodsnap_same_signer(app) ? app : nil;
}
static BOOL bloodsnap_ask_update(NSString *title, NSString *text, NSString *accept) {
    NSAlert *alert=[NSAlert new];
    alert.messageText=title;
    alert.informativeText=text;
    [alert addButtonWithTitle:accept];
    [alert addButtonWithTitle:bloodsnap_ui(@"以后再说",@"以後再說",@"Later")];
    [NSApp activateIgnoringOtherApps:YES];
    return [alert runModal]==NSAlertFirstButtonReturn;
}
static void bloodsnap_offer_manual_update(NSString *version) {
    if (bloodsnap_ask_update([bloodsnap_ui(@"发现新版本 ",@"發現新版本 ",@"Update available · ") stringByAppendingString:version],
            bloodsnap_ui(@"没能自动更新。可能是下载中断、文件没有通过校验，或应用所在位置不能写入。原来的版本不受影响，可以手动下载后替换。",@"未能自動更新。可能是下載中斷、檔案未通過驗證，或 App 所在位置無法寫入。原本的版本不受影響，可以手動下載後取代。",@"The automatic update did not finish. The download may have failed, not passed verification, or BloodSnap cannot write to its folder. Your current version is unchanged."),
            bloodsnap_ui(@"手动下载",@"手動下載",@"Download")))
        [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:[bloodsnap_releases stringByAppendingString:@"latest"]]];
}
static void bloodsnap_finish_update(NSURL *app, NSString *version, NSURL *bundle) {
    if (!app) { bloodsnap_offer_manual_update(version); return; }
    if (!bloodsnap_ask_update([NSString stringWithFormat:bloodsnap_ui(@"新版本 %@ 已下载好",@"新版本 %@ 已下載完成",@"BloodSnap %@ is ready"),version],
            bloodsnap_ui(@"重启后完成更新，设置会保留。桌面贴图和暂存图片会清空，需要的请先保存。",@"重新啟動後完成更新，設定會保留。桌面貼圖和暫存圖片會清空，需要的請先儲存。",@"Restart to finish. Settings stay. Pinned and shelved images are cleared, so save what you need."),
            bloodsnap_ui(@"重启更新",@"重新啟動並更新",@"Restart"))) return;
    if (![NSFileManager.defaultManager replaceItemAtURL:bundle withItemAtURL:app backupItemName:nil options:0 resultingItemURL:NULL error:nil]) {
        bloodsnap_offer_manual_update(version); return;
    }
    bloodsnap_mac_event_push(BLOODSNAP_EVENT_PERMISSION_RELAUNCH,0,0,0,0,0,0);
}
// Runs only when asked. Sends no account, device or usage data.
static void bloodsnap_check_update(void) {
    static BOOL checking;
    if (checking) return;
    checking=YES;
    // Each notice stays until the next one replaces it.
    bloodsnap_notice_for(bloodsnap_ui(@"正在检查更新…",@"正在檢查更新…",@"Checking for updates…"),60000);
    NSString *local=[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    NSURL *bundle=NSBundle.mainBundle.bundleURL;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0), ^{
        NSURLSession *session=[NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.ephemeralSessionConfiguration];
        NSURL *page=nil;
        NSString *latest=bloodsnap_fetch(session,[bloodsnap_releases stringByAppendingString:@"latest"],@"HEAD",&page) ? bloodsnap_release_version(page) : nil;
        BOOL newer=local && latest && [latest compare:local options:NSNumericSearch]==NSOrderedDescending;
        NSURL *app=nil, *folder=nil;
        if (newer) {
            dispatch_async(dispatch_get_main_queue(), ^{ bloodsnap_notice_for([NSString stringWithFormat:bloodsnap_ui(@"正在下载 %@…",@"正在下載 %@…",@"Downloading %@…"),latest],120000); });
            folder=[NSFileManager.defaultManager URLForDirectory:NSItemReplacementDirectory inDomain:NSUserDomainMask appropriateForURL:bundle create:YES error:nil];
            if (folder && [NSFileManager.defaultManager isWritableFileAtPath:bundle.path]) app=bloodsnap_download_update(session,latest,folder);
        }
        [session finishTasksAndInvalidate];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!latest || !local) bloodsnap_notice(bloodsnap_ui(@"检查更新失败，请检查网络后重试",@"檢查更新失敗，請檢查網路後重試",@"Could not check for updates"));
            else if (!newer) bloodsnap_notice([bloodsnap_ui(@"已是最新版本 ",@"已是最新版本 ",@"Up to date · ") stringByAppendingString:local]);
            else {
                bloodsnap_discard_toast_on_main();
                bloodsnap_finish_update(app,latest,bundle);
            }
            if (folder) [NSFileManager.defaultManager removeItemAtURL:folder error:nil];
            checking=NO;
        });
    });
}
