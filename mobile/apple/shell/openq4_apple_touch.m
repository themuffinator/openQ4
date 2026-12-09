// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * UIKit touch controls and CoreMotion gyro aim for iOS and iPadOS.
 *
 * Routes all input directly through openQ4's canonical touch channels:
 *   - Sys_SetTouchMotion() (absolute view degrees + floating movement stick)
 *   - Sys_SetTouchScreenTap() (world-GUI screen tap in -1..1 NDC)
 *   - Sys_SetTouchHudInsets() (retained HUD clearance below top chrome)
 */
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <UIKit/UIKit.h>
#import "../compat/openq4_apple_compat.h"
#if OPENQ4_HAVE_GYRO
#import <CoreMotion/CoreMotion.h>
#endif

#include "openq4_apple_blackbox.h"
#include "openq4_apple_bridge.h"
#include "openq4_apple_loc.h"
#include "openq4_apple_settings.h"
#include "openq4_apple_touch.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

// Engine C bridges (src/sys/macos/macos_sdl3_main.cpp).
extern void OpenQ4_Apple_SetTouchMotion(
	float side, float forward, float yawDeg, float pitchDeg,
	bool active, unsigned int buttons, unsigned int canceledButtons,
	int nextWeaponTaps, int reloadTaps);
extern void OpenQ4_Apple_ResetTouchMotion(void);
extern void OpenQ4_Apple_SetTouchScreenTap(float ndcX, float ndcY);
extern void OpenQ4_Apple_SetTouchHudInsets(float topWindowPoints, float bottomEdgeWindowPoints);
extern int OpenQ4_Apple_IsInGame(void);
extern int OpenQ4_Apple_IsDemoPlayback(void);

// Portable math bridges (openq4_apple_shell.mm -> AppleTouchBridge.h).
extern void OpenQ4_Apple_CoreFloatingStick(
	float originX, float originY, float curX, float curY, float maxRadius, float deadzone,
	float *outSide, float *outForward);
extern void OpenQ4_Apple_CoreTouchLook(
	float dx, float dy, float sensDegPer100Pt, bool invertY,
	float *outYaw, float *outPitch);
extern void OpenQ4_Apple_CoreGyroLook(
	float yawRadSec, float pitchRadSec, float dt, float sens, float deadzoneDegSec, bool invertY,
	float *outYaw, float *outPitch);
extern void OpenQ4_Apple_CoreTapNDC(
	float xPt, float yPt, float widthPt, float heightPt,
	float *outNdcX, float *outNdcY);
extern void OpenQ4_Apple_CoreHudInsets(
	float safeTopPt, float chromeBottomPt, float safeBottomPt, float thumbDeckTopPt, float viewHeightPt,
	float *outTopPt, float *outBottomEdgePt);

static pthread_mutex_t g_touchLock = PTHREAD_MUTEX_INITIALIZER;
static float g_moveSide = 0.0f;
static float g_moveForward = 0.0f;
static float g_accumYaw = 0.0f;
static float g_accumPitch = 0.0f;
static unsigned int g_heldButtons = 0;
static int g_pendingNextWeapon = 0;
static int g_pendingReload = 0;
static bool g_touchActive = false;
static atomic_int g_overrideVisible = -1;
static atomic_bool g_lastControlsVisible = false;

@interface OpenQ4AppleTouchButton : UIButton
@property (nonatomic, assign) unsigned int actionBit;
@property (nonatomic, assign) BOOL isImpulseReload;
@property (nonatomic, assign) BOOL isImpulseNextWeapon;
@end

@implementation OpenQ4AppleTouchButton
@end

@interface OpenQ4AppleTouchView : UIView
@property (nonatomic, strong) UIView *gameplayContainer;
@property (nonatomic, strong) UIView *chromeContainer;
@property (nonatomic, strong) UIButton *pauseButton;
@property (nonatomic, strong) UIButton *settingsButton;
@property (nonatomic, strong) UIButton *objectivesButton;
@property (nonatomic, strong) UIView *stickBaseView;
@property (nonatomic, strong) UIView *stickKnobView;
@property (nonatomic, strong) UITouch *moveTouch;
@property (nonatomic, assign) CGPoint moveOrigin;
@property (nonatomic, strong) UITouch *lookTouch;
@property (nonatomic, assign) CGPoint lookStartPoint;
@property (nonatomic, assign) CGPoint lookLastPoint;
@property (nonatomic, assign) NSTimeInterval lookStartTime;
@property (nonatomic, assign) BOOL lookDragged;
#if OPENQ4_HAVE_GYRO
@property (nonatomic, strong) CMMotionManager *motionManager;
@property (nonatomic, assign) double lastGyroTimestamp;
#endif
@end

static __weak OpenQ4AppleTouchView *g_touchView = nil;
static __weak UIWindow *g_gameWindow = nil;

static BOOL OpenQ4_HasPhysicalGamepad(void) {
	for (GCController *controller in GCController.controllers) {
		if (controller.extendedGamepad != nil || controller.microGamepad != nil) {
			return YES;
		}
	}
	return NO;
}

@implementation OpenQ4AppleTouchView

- (instancetype)initWithFrame:(CGRect)frame {
	self = [super initWithFrame:frame];
	if (self == nil) {
		return nil;
	}
	self.backgroundColor = UIColor.clearColor;
	self.multipleTouchEnabled = YES;
	self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;

	self.gameplayContainer = [[UIView alloc] initWithFrame:self.bounds];
	self.gameplayContainer.backgroundColor = UIColor.clearColor;
	self.gameplayContainer.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	self.gameplayContainer.multipleTouchEnabled = YES;
	[self addSubview:self.gameplayContainer];

	self.chromeContainer = [[UIView alloc] initWithFrame:CGRectZero];
	self.chromeContainer.backgroundColor = UIColor.clearColor;
	[self addSubview:self.chromeContainer];

	self.stickBaseView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 116, 116)];
	self.stickBaseView.backgroundColor = [UIColor colorWithWhite:1.0 alpha:0.12];
	self.stickBaseView.layer.borderColor = [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:0.65].CGColor;
	self.stickBaseView.layer.borderWidth = 2.0;
	self.stickBaseView.layer.cornerRadius = 58.0;
	self.stickBaseView.hidden = YES;
	self.stickBaseView.userInteractionEnabled = NO;
	[self.gameplayContainer addSubview:self.stickBaseView];

	self.stickKnobView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 48, 48)];
	self.stickKnobView.backgroundColor = [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:0.55];
	self.stickKnobView.layer.cornerRadius = 24.0;
	self.stickKnobView.hidden = YES;
	self.stickKnobView.userInteractionEnabled = NO;
	[self.gameplayContainer addSubview:self.stickKnobView];

	[self buildButtons];
	[self buildChrome];
#if OPENQ4_HAVE_GYRO
	self.motionManager = [CMMotionManager new];
	self.motionManager.deviceMotionUpdateInterval = 1.0 / 120.0;
#endif
	[self applyAppearance];
	return self;
}

- (OpenQ4AppleTouchButton *)makeActionButton:(NSString *)title
										 bit:(unsigned int)bit
										size:(CGFloat)size
									  accent:(BOOL)accent {
	OpenQ4AppleTouchButton *btn = [OpenQ4AppleTouchButton buttonWithType:UIButtonTypeCustom];
	btn.frame = CGRectMake(0, 0, size, size);
	btn.actionBit = bit;
	btn.layer.cornerRadius = size * 0.5;
	btn.layer.borderWidth = 1.5;
	btn.backgroundColor = accent
		? [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:0.28]
		: [UIColor colorWithWhite:0.08 alpha:0.42];
	btn.layer.borderColor = accent
		? [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:0.85].CGColor
		: [UIColor colorWithWhite:1.0 alpha:0.45].CGColor;
	btn.titleLabel.font = [UIFont systemFontOfSize:12 weight:UIFontWeightBold];
	[btn setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
	OpenQ4_Apple_SetButtonTitle(btn, title);

	[btn addTarget:self action:@selector(actionDown:) forControlEvents:UIControlEventTouchDown];
	[btn addTarget:self action:@selector(actionUp:)
		forControlEvents:(UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel)];
	return btn;
}

- (void)buildButtons {
	OpenQ4AppleTouchButton *fire = [self makeActionButton:OpenQ4_L(@"touch.fire")
													  bit:OPENQ4_TOUCH_BIT_ATTACK size:76 accent:YES];
	fire.tag = 101;
	[self.gameplayContainer addSubview:fire];

	OpenQ4AppleTouchButton *jump = [self makeActionButton:OpenQ4_L(@"touch.jump")
													  bit:OPENQ4_TOUCH_BIT_JUMP size:56 accent:NO];
	jump.tag = 102;
	[self.gameplayContainer addSubview:jump];

	OpenQ4AppleTouchButton *crouch = [self makeActionButton:OpenQ4_L(@"touch.crouch")
														bit:OPENQ4_TOUCH_BIT_CROUCH size:52 accent:NO];
	crouch.tag = 103;
	[self.gameplayContainer addSubview:crouch];

	OpenQ4AppleTouchButton *zoom = [self makeActionButton:OpenQ4_L(@"touch.zoom")
													  bit:OPENQ4_TOUCH_BIT_ZOOM size:52 accent:NO];
	zoom.tag = 104;
	[self.gameplayContainer addSubview:zoom];

	OpenQ4AppleTouchButton *reload = [self makeActionButton:OpenQ4_L(@"touch.reload")
														bit:0 size:48 accent:NO];
	reload.isImpulseReload = YES;
	reload.tag = 105;
	[self.gameplayContainer addSubview:reload];

	OpenQ4AppleTouchButton *wheel = [self makeActionButton:OpenQ4_L(@"touch.weapons")
													   bit:OPENQ4_TOUCH_BIT_WEAPON_WHEEL size:54 accent:NO];
	wheel.tag = 106;
	[self.gameplayContainer addSubview:wheel];
}

- (UIButton *)makeChromeButton:(NSString *)title selector:(SEL)sel {
	UIButton *btn = [UIButton buttonWithType:UIButtonTypeSystem];
	btn.titleLabel.font = [UIFont systemFontOfSize:13 weight:UIFontWeightSemibold];
	btn.backgroundColor = [UIColor colorWithWhite:0.1 alpha:0.62];
	btn.tintColor = UIColor.whiteColor;
	btn.layer.cornerRadius = 8.0;
	btn.layer.borderWidth = 1.0;
	btn.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.25].CGColor;
	OpenQ4_Apple_SetButtonTitle(btn, title);
	[btn addTarget:self action:sel forControlEvents:UIControlEventTouchUpInside];
	return btn;
}

- (void)buildChrome {
	self.pauseButton = [self makeChromeButton:OpenQ4_L(@"chrome.menu") selector:@selector(pauseTapped)];
	self.objectivesButton = [self makeChromeButton:OpenQ4_L(@"chrome.objectives") selector:@selector(objectivesTapped)];
	self.settingsButton = [self makeChromeButton:OpenQ4_L(@"chrome.settings") selector:@selector(settingsTapped)];
	[self.chromeContainer addSubview:self.pauseButton];
	[self.chromeContainer addSubview:self.objectivesButton];
	[self.chromeContainer addSubview:self.settingsButton];
}

- (void)layoutSubviews {
	[super layoutSubviews];
	const CGRect b = self.bounds;
	const UIEdgeInsets safe = self.safeAreaInsets;

	const CGFloat topY = MAX(safe.top, 8.0) + 4.0;
	const CGFloat chromeH = 32.0;
	const CGFloat rightX = b.size.width - MAX(safe.right, 12.0);
	self.chromeContainer.frame = CGRectMake(MAX(safe.left, 12.0), topY,
											MAX(0.0, rightX - MAX(safe.left, 12.0)), chromeH);
	self.pauseButton.frame = CGRectMake(0, 0, 68, chromeH);
	self.objectivesButton.frame = CGRectMake(76, 0, 88, chromeH);
	self.settingsButton.frame = CGRectMake(self.chromeContainer.bounds.size.width - 82, 0, 82, chromeH);

	const CGFloat bottomY = b.size.height - MAX(safe.bottom, 16.0);
	const CGFloat rightEdge = b.size.width - MAX(safe.right, 20.0);

	UIView *fire = [self.gameplayContainer viewWithTag:101];
	UIView *jump = [self.gameplayContainer viewWithTag:102];
	UIView *crouch = [self.gameplayContainer viewWithTag:103];
	UIView *zoom = [self.gameplayContainer viewWithTag:104];
	UIView *reload = [self.gameplayContainer viewWithTag:105];
	UIView *wheel = [self.gameplayContainer viewWithTag:106];

	fire.center = CGPointMake(rightEdge - 58, bottomY - 74);
	jump.center = CGPointMake(rightEdge - 48, bottomY - 166);
	crouch.center = CGPointMake(rightEdge - 148, bottomY - 56);
	zoom.center = CGPointMake(rightEdge - 134, bottomY - 136);
	reload.center = CGPointMake(rightEdge - 208, bottomY - 110);
	wheel.center = CGPointMake(MAX(safe.left, 20.0) + 44, topY + chromeH + 46);

	[self publishHudInsets];
}

- (void)publishHudInsets {
	const CGRect b = self.bounds;
	const UIEdgeInsets safe = self.safeAreaInsets;
	const CGFloat chromeBottom = self.chromeContainer.hidden ? 0.0 : CGRectGetMaxY(self.chromeContainer.frame);
	float topPt = 0.0f;
	float bottomEdgePt = 0.0f;
	OpenQ4_Apple_CoreHudInsets(
		(float)safe.top, (float)chromeBottom, (float)safe.bottom, 0.0f, (float)b.size.height,
		&topPt, &bottomEdgePt);
	OpenQ4_Apple_SetTouchHudInsets(topPt, bottomEdgePt);
}

- (void)applyAppearance {
	const float opacity = OpenQ4_Apple_SettingFloat("touchOpacity", 0.72f);
	self.gameplayContainer.alpha = fmaxf(0.15f, fminf(1.0f, opacity));
#if OPENQ4_HAVE_GYRO
	const bool wantGyro = OpenQ4_Apple_SettingFloat("gyroEnabled", 0.0f) >= 0.5f;
	if (wantGyro && self.motionManager.isDeviceMotionAvailable && !self.motionManager.isDeviceMotionActive) {
		self.lastGyroTimestamp = 0.0;
		[self.motionManager startDeviceMotionUpdates];
	} else if (!wantGyro && self.motionManager.isDeviceMotionActive) {
		[self.motionManager stopDeviceMotionUpdates];
	}
#endif
}

- (void)actionDown:(OpenQ4AppleTouchButton *)sender {
	OpenQ4_Apple_HapticImpact(OPENQ4_HAPTIC_LIGHT);
	pthread_mutex_lock(&g_touchLock);
	if (sender.isImpulseReload) {
		g_pendingReload++;
	} else if (sender.isImpulseNextWeapon) {
		g_pendingNextWeapon++;
	} else {
		g_heldButtons |= sender.actionBit;
	}
	g_touchActive = true;
	pthread_mutex_unlock(&g_touchLock);
}

- (void)actionUp:(OpenQ4AppleTouchButton *)sender {
	if (sender.actionBit == 0) {
		return;
	}
	pthread_mutex_lock(&g_touchLock);
	g_heldButtons &= ~sender.actionBit;
	pthread_mutex_unlock(&g_touchLock);
}

- (void)pauseTapped {
	OpenQ4_Apple_QueueConsoleCommand("togglemenu");
}

- (void)objectivesTapped {
	pthread_mutex_lock(&g_touchLock);
	g_heldButtons ^= OPENQ4_TOUCH_BIT_SCORES;
	g_touchActive = true;
	pthread_mutex_unlock(&g_touchLock);
}

- (void)settingsTapped {
	OpenQ4_Apple_ShowSettings();
}

- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
	// Always allow chrome buttons (Menu / Objectives / Settings).
	CGPoint chromePt = [self convertPoint:point toView:self.chromeContainer];
	UIView *chromeHit = [self.chromeContainer hitTest:chromePt withEvent:event];
	if (chromeHit != nil && chromeHit != self.chromeContainer) {
		return chromeHit;
	}
	if (self.gameplayContainer.hidden) {
		// In menus/loading, pass bare touches straight through to SDL3's view.
		return nil;
	}
	return [super hitTest:point withEvent:event];
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
	(void)event;
	const CGFloat halfW = self.bounds.size.width * 0.5;
	for (UITouch *touch in touches) {
		const CGPoint pt = [touch locationInView:self];
		if (pt.x < halfW && self.moveTouch == nil) {
			self.moveTouch = touch;
			self.moveOrigin = pt;
			self.stickBaseView.center = pt;
			self.stickKnobView.center = pt;
			self.stickBaseView.hidden = NO;
			self.stickKnobView.hidden = NO;
		} else if (self.lookTouch == nil) {
			self.lookTouch = touch;
			self.lookStartPoint = pt;
			self.lookLastPoint = pt;
			self.lookStartTime = touch.timestamp;
			self.lookDragged = NO;
		}
	}
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
	(void)event;
	const float lookSens = OpenQ4_Apple_SettingFloat("touchLookSensitivity", 42.0f);
	const bool invertY = OpenQ4_Apple_SettingFloat("invertLookY", 0.0f) >= 0.5f;

	for (UITouch *touch in touches) {
		const CGPoint pt = [touch locationInView:self];
		if (touch == self.moveTouch) {
			float side = 0.0f;
			float forward = 0.0f;
			const float maxRadius = 58.0f;
			OpenQ4_Apple_CoreFloatingStick(
				(float)self.moveOrigin.x, (float)self.moveOrigin.y,
				(float)pt.x, (float)pt.y, maxRadius, 0.0f,
				&side, &forward);
			self.stickKnobView.center = CGPointMake(
				self.moveOrigin.x + side * maxRadius,
				self.moveOrigin.y - forward * maxRadius);
			pthread_mutex_lock(&g_touchLock);
			g_moveSide = side;
			g_moveForward = forward;
			g_touchActive = true;
			pthread_mutex_unlock(&g_touchLock);
		} else if (touch == self.lookTouch) {
			const CGFloat dx = pt.x - self.lookLastPoint.x;
			const CGFloat dy = pt.y - self.lookLastPoint.y;
			self.lookLastPoint = pt;
			if (hypot(pt.x - self.lookStartPoint.x, pt.y - self.lookStartPoint.y) > 8.0) {
				self.lookDragged = YES;
			}
			float yaw = 0.0f;
			float pitch = 0.0f;
			OpenQ4_Apple_CoreTouchLook((float)dx, (float)dy, lookSens, invertY, &yaw, &pitch);
			pthread_mutex_lock(&g_touchLock);
			g_accumYaw += yaw;
			g_accumPitch += pitch;
			g_touchActive = true;
			pthread_mutex_unlock(&g_touchLock);
		}
	}
}

- (void)finishTouches:(NSSet<UITouch *> *)touches {
	for (UITouch *touch in touches) {
		if (touch == self.moveTouch) {
			self.moveTouch = nil;
			self.stickBaseView.hidden = YES;
			self.stickKnobView.hidden = YES;
			pthread_mutex_lock(&g_touchLock);
			g_moveSide = 0.0f;
			g_moveForward = 0.0f;
			pthread_mutex_unlock(&g_touchLock);
		} else if (touch == self.lookTouch) {
			const CGPoint pt = [touch locationInView:self];
			const NSTimeInterval elapsed = touch.timestamp - self.lookStartTime;
			if (!self.lookDragged && elapsed < 0.28) {
				// Short stationary tap interacts with in-world GUIs via Sys_SetTouchScreenTap.
				float ndcX = 0.0f;
				float ndcY = 0.0f;
				OpenQ4_Apple_CoreTapNDC(
					(float)pt.x, (float)pt.y,
					(float)self.bounds.size.width, (float)self.bounds.size.height,
					&ndcX, &ndcY);
				OpenQ4_Apple_SetTouchScreenTap(ndcX, ndcY);
			}
			self.lookTouch = nil;
			self.lookDragged = NO;
		}
	}
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
	(void)event;
	[self finishTouches:touches];
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
	(void)event;
	[self finishTouches:touches];
}

@end

UIWindow *OpenQ4_Apple_GameWindow(void) {
	return g_gameWindow;
}

void OpenQ4_Apple_TouchSetup(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		if (g_touchView != nil) {
			return;
		}
		UIWindowScene *scene = OpenQ4_Apple_ActiveWindowScene();
		UIWindow *window = scene.windows.firstObject;
		if (window == nil) {
			return;
		}
		g_gameWindow = window;
		OpenQ4AppleTouchView *view = [[OpenQ4AppleTouchView alloc] initWithFrame:window.bounds];
		[window addSubview:view];
		g_touchView = view;
		OpenQ4_Apple_BlackBoxLog("touch: overlay attached to window");
	});
}

void OpenQ4_Apple_TouchReassertFront(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		OpenQ4AppleTouchView *view = g_touchView;
		UIWindow *window = g_gameWindow;
		if (view == nil || window == nil) {
			return;
		}
		if (view.superview != window) {
			[window addSubview:view];
		}
		[window bringSubviewToFront:view];
	});
}

void OpenQ4_Apple_TouchRefreshAppearance(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		[g_touchView applyAppearance];
	});
}

void OpenQ4_Apple_TouchSetOverrideVisible(int mode) {
	atomic_store(&g_overrideVisible, mode);
}

void OpenQ4_Apple_PublishTouchHudInsets(void) {
	dispatch_async(dispatch_get_main_queue(), ^{
		[g_touchView publishHudInsets];
	});
}

void OpenQ4_Apple_TouchFrame(void) {
	const int overrideMode = atomic_load(&g_overrideVisible);
	const bool inGame = OpenQ4_Apple_IsInGame() != 0;
	const bool inDemo = OpenQ4_Apple_IsDemoPlayback() != 0;
	const bool alwaysShow = OpenQ4_Apple_SettingFloat("touchAlwaysShow", 0.0f) >= 0.5f;
	const bool padConnected = OpenQ4_HasPhysicalGamepad();

#if TARGET_OS_VISION
	const bool wantControls = (overrideMode == 1);
#else
	const bool wantControls = (overrideMode >= 0)
		? (overrideMode == 1)
		: (inGame && !inDemo && (alwaysShow || !padConnected));
#endif

	if (atomic_exchange(&g_lastControlsVisible, wantControls) != wantControls) {
		dispatch_async(dispatch_get_main_queue(), ^{
			OpenQ4AppleTouchView *view = g_touchView;
			if (view != nil) {
				view.gameplayContainer.hidden = !wantControls;
				[view publishHudInsets];
			}
		});
		if (!wantControls) {
			OpenQ4_Apple_ResetTouchMotion();
		}
	}

	if (!inGame) {
		return;
	}

	float gyroYaw = 0.0f;
	float gyroPitch = 0.0f;
#if OPENQ4_HAVE_GYRO
	OpenQ4AppleTouchView *view = g_touchView;
	if (view != nil && view.motionManager.isDeviceMotionActive) {
		CMDeviceMotion *motion = view.motionManager.deviceMotion;
		if (motion != nil) {
			const double ts = motion.timestamp;
			const double dt = (view.lastGyroTimestamp > 0.0 && ts > view.lastGyroTimestamp)
				? (ts - view.lastGyroTimestamp)
				: 0.0;
			view.lastGyroTimestamp = ts;
			if (dt > 0.0) {
				const float gyroSens = OpenQ4_Apple_SettingFloat("gyroSensitivity", 1.0f);
				const bool invertY = OpenQ4_Apple_SettingFloat("invertLookY", 0.0f) >= 0.5f;
				OpenQ4_Apple_CoreGyroLook(
					(float)motion.rotationRate.z, (float)motion.rotationRate.x,
					(float)dt, gyroSens, 1.5f, invertY,
					&gyroYaw, &gyroPitch);
			}
		}
	}
#endif

	pthread_mutex_lock(&g_touchLock);
	const float side = g_moveSide;
	const float forward = g_moveForward;
	const float yaw = g_accumYaw + gyroYaw;
	const float pitch = g_accumPitch + gyroPitch;
	const unsigned int buttons = g_heldButtons;
	const int nextWeapon = g_pendingNextWeapon;
	const int reload = g_pendingReload;
	const bool active = g_touchActive || fabsf(gyroYaw) > 0.0f || fabsf(gyroPitch) > 0.0f;
	g_accumYaw = 0.0f;
	g_accumPitch = 0.0f;
	g_pendingNextWeapon = 0;
	g_pendingReload = 0;
	if (side == 0.0f && forward == 0.0f && buttons == 0) {
		g_touchActive = false;
	}
	pthread_mutex_unlock(&g_touchLock);

	if (active || nextWeapon > 0 || reload > 0 || buttons != 0) {
		OpenQ4_Apple_SetTouchMotion(side, forward, yaw, pitch, active, buttons, 0u, nextWeapon, reload);
	}
}
