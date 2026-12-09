// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
#import "openq4_apple_loc.h"
#include <string.h>

NSString *OpenQ4_Apple_Localized(NSString *key) {
	if (key == nil || key.length == 0) {
		return @"";
	}
	NSString *value = [NSBundle.mainBundle localizedStringForKey:key value:@"" table:nil];
	return (value != nil && value.length > 0) ? value : key;
}

const char *OpenQ4_Apple_LocalizedCString(const char *key) {
	static char ring[8][512];
	static int slot = 0;
	slot = (slot + 1) & 7;
	char *buf = ring[slot];
	buf[0] = '\0';
	if (key == NULL || key[0] == '\0') {
		return buf;
	}
	@autoreleasepool {
		NSString *nsKey = [NSString stringWithUTF8String:key];
		NSString *text = OpenQ4_Apple_Localized(nsKey);
		const char *utf8 = text.UTF8String;
		if (utf8 != NULL) {
			strlcpy(buf, utf8, sizeof(ring[0]));
		}
	}
	return buf;
}
