// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * NSUserDefaults-backed Apple mobile settings sheet for iOS, iPadOS, and visionOS.
 *
 * Persists preferences immediately in NSUserDefaults (surviving iOS swipe-kill)
 * and pushes corresponding runtime values into openQ4 CVars and shell subsystems.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import "../compat/openq4_apple_compat.h"
#include "openq4_apple_audio.h"
#include "openq4_apple_loc.h"
#include "openq4_apple_mods.h"
#include "openq4_apple_settings.h"
#include "openq4_apple_touch.h"
#include "openq4_apple_url.h"

#include <stdio.h>

extern void OpenQ4_Apple_SetCvar(const char *name, const char *value);

static NSString *const kDefaultsPrefix = @"openq4.pref.";
static __weak UINavigationController *g_settingsNav = nil;

static NSString *PrefKey(const char *key) {
	return [kDefaultsPrefix stringByAppendingString:[NSString stringWithUTF8String:key]];
}

float OpenQ4_Apple_SettingFloat(const char *key, float fallback) {
	if (key == NULL || key[0] == '\0') {
		return fallback;
	}
	@autoreleasepool {
		NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
		NSString *fullKey = PrefKey(key);
		if ([defaults objectForKey:fullKey] == nil) {
			return fallback;
		}
		return [defaults floatForKey:fullKey];
	}
}

void OpenQ4_Apple_SettingSetFloat(const char *key, float value) {
	if (key == NULL || key[0] == '\0') {
		return;
	}
	@autoreleasepool {
		[NSUserDefaults.standardUserDefaults setFloat:value forKey:PrefKey(key)];
	}
	OpenQ4_Apple_SettingsApply();
}

void OpenQ4_Apple_SettingSetString(const char *key, const char *value) {
	if (key == NULL || key[0] == '\0') {
		return;
	}
	@autoreleasepool {
		NSString *fullKey = PrefKey(key);
		if (value == NULL || value[0] == '\0') {
			[NSUserDefaults.standardUserDefaults removeObjectForKey:fullKey];
		} else {
			[NSUserDefaults.standardUserDefaults setObject:[NSString stringWithUTF8String:value]
													forKey:fullKey];
		}
	}
	OpenQ4_Apple_SettingsApply();
}

void OpenQ4_Apple_SettingsApply(void) {
	const float renderScale = OpenQ4_Apple_SettingFloat("renderScale", 1.0f);
	char buf[32];
	snprintf(buf, sizeof(buf), "%.2f", renderScale);
	OpenQ4_Apple_SetCvar("r_screenFraction", buf);

	const bool compactFps = OpenQ4_Apple_SettingFloat("compactFps", 1.0f) >= 0.5f;
	OpenQ4_Apple_SetCvar("con_fpsCompact", compactFps ? "1" : "0");

	const int diagCorner = (int)OpenQ4_Apple_SettingFloat("diagnosticCorner", 0.0f);
	snprintf(buf, sizeof(buf), "%d", diagCorner);
	OpenQ4_Apple_SetCvar("con_diagnosticCorner", buf);

	const bool mixAudio = OpenQ4_Apple_SettingFloat("mixWithOthers", 1.0f) >= 0.5f;
	OpenQ4_Apple_AudioSetMixWithOthers(mixAudio);
	OpenQ4_Apple_TouchRefreshAppearance();
}

@interface OpenQ4AppleSettingsVC : UITableViewController
@end

@implementation OpenQ4AppleSettingsVC

- (void)viewDidLoad {
	[super viewDidLoad];
	self.title = OpenQ4_L(@"settings.title");
	self.navigationItem.rightBarButtonItem =
		[[UIBarButtonItem alloc] initWithTitle:OpenQ4_L(@"settings.done")
										 style:UIBarButtonItemStyleDone
										target:self
										action:@selector(doneTapped)];
}

- (void)doneTapped {
	[self dismissViewControllerAnimated:YES completion:nil];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)tableView {
	(void)tableView;
	return 4; // Controls, Audio & Display, Mods, Multiplayer
}

- (NSString *)tableView:(UITableView *)tableView titleForHeaderInSection:(NSInteger)section {
	(void)tableView;
	switch (section) {
		case 0: return OpenQ4_L(@"settings.section.controls");
		case 1: return OpenQ4_L(@"settings.section.display_audio");
		case 2: return OpenQ4_L(@"settings.section.mods");
		case 3: return OpenQ4_L(@"settings.section.multiplayer");
		default: return nil;
	}
}

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section {
	(void)tableView;
	switch (section) {
		case 0: return 4; // Touch sensitivity, Gyro aim, Invert look Y, Always show touch
		case 1: return 3; // Render scale, Mix with other audio, Compact FPS
		case 2: return 1; // Active data-only mod
		case 3: return 1; // Direct connect
		default: return 0;
	}
}

- (UISwitch *)makeToggle:(const char *)key fallback:(BOOL)fallback {
	UISwitch *sw = [UISwitch new];
	sw.on = OpenQ4_Apple_SettingFloat(key, fallback ? 1.0f : 0.0f) >= 0.5f;
	sw.accessibilityIdentifier = [NSString stringWithUTF8String:key];
	[sw addTarget:self action:@selector(switchChanged:) forControlEvents:UIControlEventValueChanged];
	return sw;
}

- (void)switchChanged:(UISwitch *)sender {
	if (sender.accessibilityIdentifier.length > 0) {
		OpenQ4_Apple_SettingSetFloat(sender.accessibilityIdentifier.UTF8String, sender.isOn ? 1.0f : 0.0f);
	}
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath {
	UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
	cell.selectionStyle = UITableViewCellSelectionStyleNone;

	if (indexPath.section == 0) {
		if (indexPath.row == 0) {
			cell.textLabel.text = OpenQ4_L(@"settings.touch_sensitivity");
			cell.detailTextLabel.text = [NSString stringWithFormat:@"%.0f",
				OpenQ4_Apple_SettingFloat("touchLookSensitivity", 42.0f)];
			cell.selectionStyle = UITableViewCellSelectionStyleDefault;
		} else if (indexPath.row == 1) {
			cell.textLabel.text = OpenQ4_L(@"settings.gyro_aim");
			cell.accessoryView = [self makeToggle:"gyroEnabled" fallback:NO];
		} else if (indexPath.row == 2) {
			cell.textLabel.text = OpenQ4_L(@"settings.invert_y");
			cell.accessoryView = [self makeToggle:"invertLookY" fallback:NO];
		} else {
			cell.textLabel.text = OpenQ4_L(@"settings.touch_always_show");
			cell.accessoryView = [self makeToggle:"touchAlwaysShow" fallback:NO];
		}
	} else if (indexPath.section == 1) {
		if (indexPath.row == 0) {
			cell.textLabel.text = OpenQ4_L(@"settings.render_scale");
			cell.detailTextLabel.text = [NSString stringWithFormat:@"%.0f%%",
				OpenQ4_Apple_SettingFloat("renderScale", 1.0f) * 100.0f];
			cell.selectionStyle = UITableViewCellSelectionStyleDefault;
		} else if (indexPath.row == 1) {
			cell.textLabel.text = OpenQ4_L(@"settings.audio_mix");
			cell.accessoryView = [self makeToggle:"mixWithOthers" fallback:YES];
		} else {
			cell.textLabel.text = OpenQ4_L(@"settings.compact_fps");
			cell.accessoryView = [self makeToggle:"compactFps" fallback:YES];
		}
	} else if (indexPath.section == 2) {
		cell.textLabel.text = OpenQ4_L(@"settings.active_mod");
		cell.detailTextLabel.text = OpenQ4_Apple_ActiveModDisplayName();
		cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
		cell.selectionStyle = UITableViewCellSelectionStyleDefault;
	} else if (indexPath.section == 3) {
		cell.textLabel.text = OpenQ4_L(@"settings.direct_connect");
		cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
		cell.selectionStyle = UITableViewCellSelectionStyleDefault;
	}
	return cell;
}

- (void)tableView:(UITableView *)tableView didSelectRowAtIndexPath:(NSIndexPath *)indexPath {
	[tableView deselectRowAtIndexPath:indexPath animated:YES];
	if (indexPath.section == 0 && indexPath.row == 0) {
		// Cycle sensitivity presets: 28, 42, 60, 80 deg/100pt.
		const float cur = OpenQ4_Apple_SettingFloat("touchLookSensitivity", 42.0f);
		const float next = (cur < 35.0f) ? 42.0f : (cur < 52.0f) ? 60.0f : (cur < 70.0f) ? 80.0f : 28.0f;
		OpenQ4_Apple_SettingSetFloat("touchLookSensitivity", next);
		[tableView reloadRowsAtIndexPaths:@[ indexPath ] withRowAnimation:UITableViewRowAnimationNone];
	} else if (indexPath.section == 1 && indexPath.row == 0) {
		// Cycle render scale steps: 100%, 85%, 75%, 65%.
		const float cur = OpenQ4_Apple_SettingFloat("renderScale", 1.0f);
		const float next = (cur > 0.92f) ? 0.85f : (cur > 0.80f) ? 0.75f : (cur > 0.70f) ? 0.65f : 1.0f;
		OpenQ4_Apple_SettingSetFloat("renderScale", next);
		[tableView reloadRowsAtIndexPaths:@[ indexPath ] withRowAnimation:UITableViewRowAnimationNone];
	} else if (indexPath.section == 2 && indexPath.row == 0) {
		[self presentModSelector];
	} else if (indexPath.section == 3 && indexPath.row == 0) {
		[self presentDirectConnectPrompt];
	}
}

- (void)presentModSelector {
	UIAlertController *sheet =
		[UIAlertController alertControllerWithTitle:OpenQ4_L(@"settings.active_mod")
											message:OpenQ4_L(@"mods.restart_note")
									 preferredStyle:UIAlertControllerStyleActionSheet];
	[sheet addAction:[UIAlertAction actionWithTitle:OpenQ4_L(@"mods.none")
											  style:UIAlertActionStyleDefault
											handler:^(UIAlertAction *a) {
												(void)a;
												OpenQ4_Apple_SetActiveMod("");
												[self.tableView reloadData];
											}]];
	for (OpenQ4AppleModInfo *mod in OpenQ4_Apple_ScanMods()) {
		NSString *label = mod.hasNativeCodeWarning
			? [NSString stringWithFormat:OpenQ4_L(@"mods.native_code_blocked"), mod.displayName]
			: mod.displayName;
		UIAlertAction *act = [UIAlertAction actionWithTitle:label
													  style:UIAlertActionStyleDefault
													handler:^(UIAlertAction *a) {
														(void)a;
														if (!mod.hasNativeCodeWarning) {
															OpenQ4_Apple_SetActiveMod(mod.directoryName.UTF8String);
															[self.tableView reloadData];
														}
													}];
		act.enabled = !mod.hasNativeCodeWarning;
		[sheet addAction:act];
	}
	[sheet addAction:[UIAlertAction actionWithTitle:OpenQ4_L(@"settings.cancel")
											  style:UIAlertActionStyleCancel
											handler:nil]];
	sheet.popoverPresentationController.sourceView = self.view;
	sheet.popoverPresentationController.sourceRect = CGRectMake(self.view.bounds.size.width * 0.5, 120, 1, 1);
	[self presentViewController:sheet animated:YES completion:nil];
}

- (void)presentDirectConnectPrompt {
	UIAlertController *alert =
		[UIAlertController alertControllerWithTitle:OpenQ4_L(@"settings.direct_connect")
											message:OpenQ4_L(@"settings.direct_connect_prompt")
									 preferredStyle:UIAlertControllerStyleAlert];
	[alert addTextFieldWithConfigurationHandler:^(UITextField *field) {
		field.placeholder = @"192.168.1.10:28004";
		field.keyboardType = UIKeyboardTypeURL;
		field.autocorrectionType = UITextAutocorrectionTypeNo;
	}];
	[alert addAction:[UIAlertAction actionWithTitle:OpenQ4_L(@"settings.connect")
											  style:UIAlertActionStyleDefault
											handler:^(UIAlertAction *a) {
												(void)a;
												NSString *host = alert.textFields.firstObject.text ?: @"";
												NSString *url = [NSString stringWithFormat:@"openq4://connect/%@", host];
												OpenQ4_Apple_HandleURL(url.UTF8String);
												[self dismissViewControllerAnimated:YES completion:nil];
											}]];
	[alert addAction:[UIAlertAction actionWithTitle:OpenQ4_L(@"settings.cancel")
											  style:UIAlertActionStyleCancel
											handler:nil]];
	[self presentViewController:alert animated:YES completion:nil];
}

@end

void OpenQ4_Apple_ShowSettings(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		if (g_settingsNav != nil) {
			return;
		}
		UIWindow *window = OpenQ4_Apple_GameWindow() ?: OpenQ4_Apple_ActiveWindowScene().windows.firstObject;
		UIViewController *root = window.rootViewController;
		while (root.presentedViewController != nil) {
			root = root.presentedViewController;
		}
		if (root == nil) {
			return;
		}
		OpenQ4AppleSettingsVC *vc = [[OpenQ4AppleSettingsVC alloc] initWithStyle:UITableViewStyleInsetGrouped];
		UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:vc];
		nav.modalPresentationStyle = UIModalPresentationFormSheet;
		g_settingsNav = nav;
		[root presentViewController:nav animated:YES completion:nil];
	});
}

void OpenQ4_Apple_HideSettings(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		UINavigationController *nav = g_settingsNav;
		if (nav != nil) {
			[nav dismissViewControllerAnimated:YES completion:nil];
		}
	});
}
