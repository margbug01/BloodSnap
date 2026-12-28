#pragma once

static void bloodsnap_draw_copy_button(CGContextRef c, NSRect r, BOOL dark, BOOL hover, NSAttributedString *label, CGFloat scale) {
    NSColor *top=bloodsnap_fx_color(dark?0x367af1:0x256fef), *bottom=bloodsnap_fx_color(dark?0x2664da:0x185ad7);
    if (hover) {
        top=[top blendedColorWithFraction:.07 ofColor:NSColor.whiteColor];
        bottom=[bottom blendedColorWithFraction:.04 ofColor:NSColor.whiteColor];
    }
    CGContextSaveGState(c);
    CGContextSetShadowWithColor(c,CGSizeMake(0,.9),hover?3.2:2,[bottom colorWithAlphaComponent:dark?(hover?.4:.3):(hover?.28:.2)].CGColor);
    bloodsnap_fx_round(c,r,5.8,bottom,0);
    CGContextRestoreGState(c);
    CGContextSaveGState(c);
    CGPathRef outer=CGPathCreateWithRoundedRect(r,5.8,5.8,NULL);
    CGContextAddPath(c,outer); CGContextClip(c); CGPathRelease(outer);
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGGradientRef fill=CGGradientCreateWithColors(space,(__bridge CFArrayRef)@[(__bridge id)top.CGColor,(__bridge id)bottom.CGColor],NULL);
    CGPoint start=CGPointMake(NSMidX(r),NSMinY(r)), end=CGPointMake(NSMidX(r),NSMaxY(r));
    CGContextDrawLinearGradient(c,fill,start,end,0); CGGradientRelease(fill);
    CGPathRef rim=CGPathCreateWithRoundedRect(NSInsetRect(r,.75,.75),5.05,5.05,NULL);
    CGContextAddPath(c,rim); CGPathRelease(rim);
    CGContextSetLineWidth(c,1); CGContextReplacePathWithStrokedPath(c); CGContextClip(c);
    NSArray *colors=@[(__bridge id)[NSColor.whiteColor colorWithAlphaComponent:hover?.3:.24].CGColor,
                      (__bridge id)[NSColor.whiteColor colorWithAlphaComponent:hover?.08:.05].CGColor,
                      (__bridge id)[bloodsnap_fx_color(0) colorWithAlphaComponent:46./255].CGColor];
    CGFloat stops[]={0,.38,1};
    CGGradientRef ring=CGGradientCreateWithColors(space,(__bridge CFArrayRef)colors,stops);
    CGContextDrawLinearGradient(c,ring,start,end,0); CGGradientRelease(ring); CGColorSpaceRelease(space);
    CGContextRestoreGState(c);
    CGContextSaveGState(c);
    bloodsnap_fx_round(c,NSInsetRect(r,.375,.375),5.425,[NSColor.blackColor colorWithAlphaComponent:dark?.34:.14],.75);
    CGFloat width=10, text=label.size.width;
    CGFloat x=round((NSMidX(r)-(width+4.5+text)*.5)*scale)/scale;
    CGContextSetShadowWithColor(c,CGSizeMake(0,.5),.8,[bloodsnap_fx_color(0) colorWithAlphaComponent:36./255].CGColor);
    bloodsnap_draw_ink(c,@"checkmark",10.5,NSFontWeightSemibold,NSMakePoint(x+width/2,NSMidY(r)),[NSColor.whiteColor colorWithAlphaComponent:.98]);
    bloodsnap_fx_label(c,label.string,NSMakeRect(x+width+4.5,NSMinY(r),text+2,NSHeight(r)),[label attribute:NSFontAttributeName atIndex:0 effectiveRange:NULL],NSColor.whiteColor,NSTextAlignmentLeft);
    CGContextRestoreGState(c);
}
