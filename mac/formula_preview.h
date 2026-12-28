#pragma once
// Emit only MathML tags we construct. OCR and provider text is always escaped.
static NSString *bloodsnap_math_group(NSString *s, NSUInteger *cursor, NSUInteger depth, BOOL single) {
    if (depth>32) { *cursor=s.length; return @""; }
    NSMutableString *result=[NSMutableString string];
    NSDictionary *symbols=@{@"sum":@"∑",@"int":@"∫",@"prod":@"∏",@"infty":@"∞",@"times":@"×",@"cdot":@"·",@"pm":@"±",@"leq":@"≤",@"geq":@"≥",@"pi":@"π",@"theta":@"θ",@"alpha":@"α",@"beta":@"β",@"gamma":@"γ",@"Delta":@"Δ",@"partial":@"∂",@"sigma":@"σ",@"lambda":@"λ",@"rightarrow":@"→",@"neq":@"≠"};
    while (*cursor<s.length) {
        unichar c=[s characterAtIndex:(*cursor)++];
        if (c=='}') break;
        if ([[NSCharacterSet whitespaceAndNewlineCharacterSet] characterIsMember:c] || c=='$') continue;
        NSString *atom=nil;
        if (c=='{') atom=bloodsnap_math_group(s,cursor,depth+1,NO);
        else if (c=='\\') {
            NSUInteger start=*cursor;
            while (*cursor<s.length && [NSCharacterSet.letterCharacterSet characterIsMember:[s characterAtIndex:*cursor]]) (*cursor)++;
            NSString *cmd=[s substringWithRange:NSMakeRange(start,*cursor-start)];
            if ([cmd isEqual:@"frac"] || [cmd isEqual:@"dfrac"]) {
                NSString *a=bloodsnap_math_group(s,cursor,depth+1,YES);
                NSString *b=bloodsnap_math_group(s,cursor,depth+1,YES);
                atom=[NSString stringWithFormat:@"<mfrac>%@%@</mfrac>",a,b];
            } else if ([cmd isEqual:@"sqrt"]) atom=[NSString stringWithFormat:@"<msqrt>%@</msqrt>",bloodsnap_math_group(s,cursor,depth+1,YES)];
            else if ([cmd isEqual:@"left"] || [cmd isEqual:@"right"]) continue;
            else atom=[NSString stringWithFormat:@"<mo>%@</mo>",symbols[cmd] ?: cmd];
        } else {
            NSString *value=c=='<'?@"&lt;":c=='>'?@"&gt;":c=='&'?@"&amp;":[NSString stringWithCharacters:&c length:1];
            NSString *tag=[NSCharacterSet.decimalDigitCharacterSet characterIsMember:c]?@"mn":[NSCharacterSet.letterCharacterSet characterIsMember:c]?@"mi":@"mo";
            atom=[NSString stringWithFormat:@"<%@>%@</%@>",tag,value,tag];
        }
        while (!single && *cursor<s.length) {
            unichar op=[s characterAtIndex:*cursor];
            if (op!='^' && op!='_') break;
            (*cursor)++;
            NSString *script=bloodsnap_math_group(s,cursor,depth+1,YES);
            if (*cursor<s.length && [s characterAtIndex:*cursor]==(op=='^'?'_':'^')) {
                (*cursor)++;
                NSString *other=bloodsnap_math_group(s,cursor,depth+1,YES);
                atom=[NSString stringWithFormat:@"<msubsup>%@%@%@</msubsup>",atom,op=='_'?script:other,op=='_'?other:script];
            } else {
                NSString *tag=op=='^'?@"msup":@"msub";
                atom=[NSString stringWithFormat:@"<%@>%@%@</%@>",tag,atom,script,tag];
            }
        }
        [result appendString:atom];
        if (single) break;
    }
    return [NSString stringWithFormat:@"<mrow>%@</mrow>",result];
}
static NSString *bloodsnap_formula_html(NSString *text) {
    NSString *markup=@"…";
    if (text.length<=4096) {
        NSString *body=[text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        NSString *left=@"", *right=@"";
        for (NSString *env in @[@"matrix",@"pmatrix",@"bmatrix",@"vmatrix",@"aligned",@"cases"]) {
            NSString *begin=[NSString stringWithFormat:@"\\begin{%@}",env];
            NSString *end=[NSString stringWithFormat:@"\\end{%@}",env];
            if (![body hasPrefix:begin] || ![body hasSuffix:end]) continue;
            body=[body substringWithRange:NSMakeRange(begin.length,body.length-begin.length-end.length)];
            if ([env isEqual:@"pmatrix"]) { left=@"("; right=@")"; }
            if ([env isEqual:@"bmatrix"]) { left=@"["; right=@"]"; }
            if ([env isEqual:@"vmatrix"]) left=right=@"|";
            if ([env isEqual:@"cases"]) left=@"{";
            body=[body stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
            break;
        }
        NSArray *rows=[[body stringByReplacingOccurrencesOfString:@"\\\\" withString:@"\n"] componentsSeparatedByString:@"\n"];
        NSMutableString *table=[NSMutableString string];
        for (NSString *row in rows) {
            if (![row stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet].length) continue;
            [table appendString:@"<mtr>"];
            for (NSString *cell in [row componentsSeparatedByString:@"&"]) {
                NSUInteger cursor=0;
                [table appendFormat:@"<mtd>%@</mtd>",bloodsnap_math_group(cell,&cursor,0,NO)];
            }
            [table appendString:@"</mtr>"];
        }
        markup=[NSString stringWithFormat:@"<mrow><mo>%@</mo><mtable>%@</mtable><mo>%@</mo></mrow>",left,table,right];
    }
    return [NSString stringWithFormat:@"<!doctype html><meta charset=utf-8><meta http-equiv='Content-Security-Policy' content=\"default-src 'none';style-src 'unsafe-inline'\"><style>:root{color-scheme:light dark}math{font-size:24px;padding:14px}</style><math display='block'>%@</math>",markup];
}
static NSString *bloodsnap_math_text(NSString *plain) {
    NSMutableString *text=plain.mutableCopy;
    NSDictionary *replace=@{@"×":@"\\times ",@"÷":@"\\div ",@"π":@"\\pi ",@"²":@"^{2}",@"³":@"^{3}",@"≤":@"\\leq ",@"≥":@"\\geq ",@"∞":@"\\infty ",@"∫":@"\\int ",@"∑":@"\\sum ",@"√":@"\\sqrt ",@"−":@"-"};
    for (NSString *key in replace) [text replaceOccurrencesOfString:key withString:replace[key] options:0 range:NSMakeRange(0,text.length)];
    return text;
}
