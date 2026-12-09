// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * visionOS 3D panel enter/exit ordering, 2D window parking, opaque blackout
 * curtain, and renderer-teardown deferral coordinator.
 *
 * Enter sequence:
 *   curtain up -> r_stereoExternalPanel 1 -> park 2D window to 480 pt card ->
 *   openImmersiveSpace (parking BEFORE opening prevents CompositorLayer
 *   scene-reconfiguration invalidation).
 *
 * Exit sequence:
 *   stop compositor thread -> dismissImmersiveSpace -> restore 2D window ->
 *   r_stereoExternalPanel 0 -> curtain down.
 */
#import "openq4_vision_3d.h"
#import "openq4_immersive.h"

#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>

#import "../shell/openq4_apple_blackbox.h"
#import "../shell/openq4_apple_bridge.h"
#import "../shell/openq4_apple_loc.h"
#import "../shell/openq4_apple_touch.h"

#include <stdatomic.h>

extern void OpenQ4_SetImmersiveMode(_Bool on);
extern void OpenQ4_VK_StereoPanelInvalidate(void);

static const CGFloat kOpenQ4ParkWidthPt = 480.0;

static atomic_int g_wanted3D = 0;
static atomic_int g_exitInFlight = 0;
static atomic_int g_teardownExitRequested = 0;
static int g_spaceRequested = 0;
static int g_finalizePending = 0;
static int g_reenterQueued = 0;
static unsigned int g_exitGen = 0;
static CGSize g_pre3dWindowSize = { 0.0, 0.0 };
static UIView *g_curtainView = nil;
static NSMutableArray<UIView *> *g_hiddenMetalViews = nil;

static UIWindow *FindGameWindow(void) {
	UIWindow *game = OpenQ4_Apple_GameWindow();
	if (game != nil) {
		return game;
	}
	for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
		if ([scene isKindOfClass:UIWindowScene.class]) {
			UIWindow *w = ((UIWindowScene *)scene).windows.firstObject;
			if (w != nil) {
				return w;
			}
		}
	}
	return nil;
}

static void CollectMetalViews(UIView *view, NSMutableArray<UIView *> *out) {
	if ([view.layer isKindOfClass:CAMetalLayer.class]) {
		[out addObject:view];
	}
	for (UIView *sub in view.subviews) {
		CollectMetalViews(sub, out);
	}
}

static void SetMetalViewsHidden(BOOL hidden, UIWindow *win) {
	if (hidden) {
		if (g_hiddenMetalViews == nil) {
			g_hiddenMetalViews = [NSMutableArray array];
		}
		NSMutableArray<UIView *> *found = [NSMutableArray array];
		if (win != nil) {
			CollectMetalViews(win, found);
		}
		for (UIView *v in found) {
			if (![g_hiddenMetalViews containsObject:v]) {
				[g_hiddenMetalViews addObject:v];
			}
			v.hidden = YES;
		}
	} else {
		for (UIView *v in g_hiddenMetalViews) {
			v.hidden = NO;
		}
		[g_hiddenMetalViews removeAllObjects];
	}
}

static void SetCurtainVisible(BOOL show) {
	if (show) {
		if (g_curtainView != nil) {
			[g_curtainView.superview bringSubviewToFront:g_curtainView];
			return;
		}
		UIWindow *win = FindGameWindow();
		if (win == nil) {
			return;
		}
		UIView *curtain = [UIView new];
		curtain.backgroundColor = UIColor.blackColor;
		curtain.opaque = YES;
		curtain.alpha = 1.0;
		curtain.tag = OPENQ4_APPLE_CURTAIN_TAG;
		curtain.translatesAutoresizingMaskIntoConstraints = NO;

		UILabel *label = [UILabel new];
		label.text = OpenQ4_L(@"vision3d.playing_in_3d");
		label.textColor = [UIColor colorWithWhite:0.88 alpha:1.0];
		label.font = [UIFont systemFontOfSize:24 weight:UIFontWeightSemibold];
		label.textAlignment = NSTextAlignmentCenter;
		label.adjustsFontSizeToFitWidth = YES;
		label.minimumScaleFactor = 0.6;
		label.translatesAutoresizingMaskIntoConstraints = NO;
		[curtain addSubview:label];

		[win addSubview:curtain];
		SetMetalViewsHidden(YES, win);
		[NSLayoutConstraint activateConstraints:@[
			[curtain.leadingAnchor constraintEqualToAnchor:win.leadingAnchor],
			[curtain.trailingAnchor constraintEqualToAnchor:win.trailingAnchor],
			[curtain.topAnchor constraintEqualToAnchor:win.topAnchor],
			[curtain.bottomAnchor constraintEqualToAnchor:win.bottomAnchor],
			[label.centerXAnchor constraintEqualToAnchor:curtain.centerXAnchor],
			[label.centerYAnchor constraintEqualToAnchor:curtain.centerYAnchor],
			[label.widthAnchor constraintLessThanOrEqualToAnchor:curtain.widthAnchor multiplier:0.9],
		]];
		g_curtainView = curtain;
	} else {
		SetMetalViewsHidden(NO, nil);
		[g_curtainView removeFromSuperview];
		g_curtainView = nil;
	}
}

static void RequestWindowSize(CGSize size) {
	UIWindow *win = FindGameWindow();
	UIWindowScene *scene = win.windowScene;
	if (scene == nil || size.width < 1.0 || size.height < 1.0) {
		return;
	}
	UIWindowSceneGeometryPreferencesVision *prefs =
		[[UIWindowSceneGeometryPreferencesVision alloc] initWithSize:size];
	[scene requestGeometryUpdateWithPreferences:prefs errorHandler:^(NSError *error) {
		OpenQ4_Apple_BlackBoxLog("xr3d: window geometry request failed: %s",
								 error.localizedDescription.UTF8String);
	}];
}

static void ParkWindowBeforeImmersive(void) {
	UIWindow *win = FindGameWindow();
	if (win != nil && g_pre3dWindowSize.width < 1.0) {
		g_pre3dWindowSize = win.bounds.size;
	}
	float dist = 0.0f, halfW = 0.0f, halfH = 0.0f, height = 0.0f;
	OpenQ4_Immersive_GetPanel(&dist, &halfW, &halfH, &height);
	const CGFloat aspect = (halfH > 0.01f) ? (CGFloat)(halfW / halfH) : (16.0 / 9.0);
	RequestWindowSize(CGSizeMake(kOpenQ4ParkWidthPt, kOpenQ4ParkWidthPt / aspect));
	SetCurtainVisible(YES);
}

static void RestoreWindowAfterImmersive(void) {
	if (g_pre3dWindowSize.width < 1.0) {
		return;
	}
	const CGSize restore = g_pre3dWindowSize;
	g_pre3dWindowSize = CGSizeZero;
	RequestWindowSize(restore);
}

static void Enter3DOnMain(void) {
	atomic_store(&g_wanted3D, 1);
	g_finalizePending = 0;
	g_spaceRequested = 0;
	SetCurtainVisible(YES);
	OpenQ4_Apple_QueueConsoleCommand("r_stereoExternalPanel 1");
	ParkWindowBeforeImmersive();

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.75 * NSEC_PER_SEC)),
				   dispatch_get_main_queue(), ^{
		if (!atomic_load(&g_wanted3D)) {
			return;
		}
		g_spaceRequested = 1;
		OpenQ4_SetImmersiveMode(true);
	});
}

static void DismissWhenThreadStopped(int triesLeft, unsigned int gen) {
	if (gen != g_exitGen) {
		return;
	}
	if (openq4_immRunning && triesLeft > 0) {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.02 * NSEC_PER_SEC)),
					   dispatch_get_main_queue(), ^{
			DismissWhenThreadStopped(triesLeft - 1, gen);
		});
		return;
	}
	if (!g_spaceRequested) {
		OpenQ4_Vision3D_Finalize();
		return;
	}
	g_spaceRequested = 0;
	OpenQ4_SetImmersiveMode(false);
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3.0 * NSEC_PER_SEC)),
				   dispatch_get_main_queue(), ^{
		if (gen == g_exitGen && g_finalizePending && !atomic_load(&g_wanted3D)) {
			OpenQ4_Vision3D_Finalize();
		}
	});
}

void OpenQ4_Vision3D_Set(int on) {
	dispatch_async(dispatch_get_main_queue(), ^{
		const int wanted = (atomic_load(&g_wanted3D) || g_reenterQueued) ? 1 : 0;
		if ((on != 0) == wanted) {
			return;
		}
		if (on != 0) {
			if (atomic_load(&g_exitInFlight)) {
				g_reenterQueued = 1;
				return;
			}
			Enter3DOnMain();
		} else {
			if (g_reenterQueued) {
				g_reenterQueued = 0;
				return;
			}
			atomic_store(&g_wanted3D, 0);
			g_exitGen++;
			atomic_store(&g_exitInFlight, 1);
			g_finalizePending = 1;
			openq4_immStop = 1;
			OpenQ4_VK_StereoPanelInvalidate();
			DismissWhenThreadStopped(50, g_exitGen);
		}
	});
}

int OpenQ4_Vision3D_IsOn(void) {
	return atomic_load(&g_wanted3D);
}

void OpenQ4_Vision3D_SpaceOpened(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		if (atomic_load(&g_wanted3D)) {
			SetCurtainVisible(YES);
		}
	});
}

void OpenQ4_Vision3D_ImmersiveEnded(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		atomic_store(&g_wanted3D, 0);
		g_exitGen++;
		atomic_store(&g_exitInFlight, 1);
		g_finalizePending = 1;
		g_spaceRequested = 0;
		OpenQ4_VK_StereoPanelInvalidate();
		OpenQ4_SetImmersiveMode(false);
	});
}

void OpenQ4_Vision3D_Finalize(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		if (!g_finalizePending) {
			return;
		}
		g_finalizePending = 0;
		RestoreWindowAfterImmersive();
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.45 * NSEC_PER_SEC)),
					   dispatch_get_main_queue(), ^{
			SetMetalViewsHidden(NO, nil);
			OpenQ4_Apple_QueueConsoleCommand("r_stereoExternalPanel 0");
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.35 * NSEC_PER_SEC)),
						   dispatch_get_main_queue(), ^{
				SetCurtainVisible(NO);
				atomic_store(&g_exitInFlight, 0);
				if (g_reenterQueued) {
					g_reenterQueued = 0;
					Enter3DOnMain();
				}
			});
		});
	});
}

int OpenQ4_Vision3D_HoldRendererTeardown(void) {
	const int busy = atomic_load(&g_wanted3D) || atomic_load(&g_exitInFlight) || openq4_immRunning;
	if (!busy) {
		atomic_store(&g_teardownExitRequested, 0);
		return 0;
	}
	if (atomic_load(&g_wanted3D) && !atomic_exchange(&g_teardownExitRequested, 1)) {
		OpenQ4_Apple_BlackBoxLog("xr3d: renderer teardown requested while in 3D — leaving 3D first");
		OpenQ4_Vision3D_Set(0);
	}
	return 1;
}

void OpenQ4_Vision3D_NoteLayoutCaps(int dedicated, int layered, int shared,
									int supportsFov, int wantFov, int fovEnabled) {
	OpenQ4_Apple_BlackBoxLog("xr3d: caps dedicated=%d layered=%d shared=%d supportsFov=%d wantFov=%d fov=%d",
							 dedicated, layered, shared, supportsFov, wantFov, fovEnabled);
}

void OpenQ4_Vision3D_NoteSpatialAudio(int state) {
	OpenQ4_Apple_BlackBoxLog("xr3d: spatial audio state=%d", state);
}
