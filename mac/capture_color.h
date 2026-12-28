#pragma once
#import <AppKit/AppKit.h>

typedef NS_ENUM(NSInteger, BloodSnapColorFormat) { BloodSnapHex, BloodSnapRGB, BloodSnapHSL, BloodSnapHSV };

static NSString *bloodsnap_format_sample(BloodSnapColorFormat format, int r, int g, int b) {
    if (format == BloodSnapHex) return [NSString stringWithFormat:@"#%02X%02X%02X", r,g,b];
    if (format == BloodSnapRGB) return [NSString stringWithFormat:@"rgb(%d, %d, %d)", r,g,b];
    double red = r/255.0, green = g/255.0, blue = b/255.0;
    double hi = MAX(red, MAX(green,blue)), lo = MIN(red, MIN(green,blue));
    double delta = hi-lo, lightness = (hi+lo)/2, hue = 0, saturation = 0;
    if (delta > 0) {
        if (hi == red) hue = (green-blue)/delta;
        else if (hi == green) hue = 2+(blue-red)/delta;
        else hue = 4+(red-green)/delta;
        if (hue < 0) hue += 6;
        saturation = delta / (format == BloodSnapHSL ? 1-fabs(2*lightness-1) : hi);
    }
    return [NSString stringWithFormat:@"%@(%ld, %ld%%, %ld%%)", format == BloodSnapHSL ? @"hsl" : @"hsv",
            lround(hue*60)%360, lround(saturation*100), lround((format == BloodSnapHSL ? lightness : hi)*100)];
}
