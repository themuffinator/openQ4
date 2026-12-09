/*
 * openq4_apple_compat.h — UIKit compatibility helpers shared between iOS/iPadOS
 * and visionOS shells.
 *
 * Always test TARGET_OS_VISION before TARGET_OS_IPHONE because visionOS sets both.
 */
#pragma once

#import <UIKit/UIKit.h>
#include <TargetConditionals.h>

static inline UIWindowScene *OpenQ4_Apple_ActiveWindowScene(void) {
	for (UIScene *s in UIApplication.sharedApplication.connectedScenes) {
		if ([s isKindOfClass:UIWindowScene.class] &&
			s.activationState == UISceneActivationStateForegroundActive) {
			return (UIWindowScene *)s;
		}
	}
	for (UIScene *s in UIApplication.sharedApplication.connectedScenes) {
		if ([s isKindOfClass:UIWindowScene.class]) {
			return (UIWindowScene *)s;
		}
	}
	return nil;
}

static inline CGFloat OpenQ4_Apple_NativeScaleForView(UIView *view) {
#if TARGET_OS_VISION
	UIWindowScene *ws = view.window.windowScene ?: OpenQ4_Apple_ActiveWindowScene();
	CGFloat s = ws ? ws.traitCollection.displayScale : 0.0;
	return s > 0.0 ? s : 2.0;
#else
	return (view.window != nil) ? view.window.screen.nativeScale
								: UIScreen.mainScreen.nativeScale;
#endif
}

static inline float OpenQ4_Apple_MaxFramesPerSecond(void) {
#if TARGET_OS_VISION
	return 90.0f;
#else
	return (float)UIScreen.mainScreen.maximumFramesPerSecond;
#endif
}

#define OPENQ4_HAPTIC_LIGHT  0
#define OPENQ4_HAPTIC_MEDIUM 1

static inline void OpenQ4_Apple_HapticImpact(int style) {
#if TARGET_OS_VISION
	(void)style;
#else
	[[[UIImpactFeedbackGenerator alloc]
		initWithStyle:(UIImpactFeedbackStyle)style] impactOccurred];
#endif
}

static inline void OpenQ4_Apple_SetButtonTitle(UIButton *button, NSString *title) {
	if (button == nil) {
		return;
	}
	[button setTitle:title forState:UIControlStateNormal];
#if TARGET_OS_VISION
	UIFont *font = button.titleLabel.font;
	NSAttributedString *attributed = [[NSAttributedString alloc]
		initWithString:(title ?: @"")
			attributes:(font != nil ? @{ NSFontAttributeName : font } : @{})];
	UIButtonConfiguration *cfg = button.configuration;
	if (cfg == nil) {
		cfg = [UIButtonConfiguration plainButtonConfiguration];
		cfg.contentInsets = NSDirectionalEdgeInsetsZero;
	}
	cfg.attributedTitle = attributed;
	button.configuration = cfg;
#endif
}

#if TARGET_OS_VISION
#define OPENQ4_HAVE_GYRO 0
#define OPENQ4_HAVE_INTERFACE_ORIENTATION 0
#else
#define OPENQ4_HAVE_GYRO 1
#define OPENQ4_HAVE_INTERFACE_ORIENTATION 1
#endif
