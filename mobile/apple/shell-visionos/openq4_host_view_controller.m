// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * UIKit host view controller that boots the openQ4 engine under visionOS's
 * SwiftUI @main App entry point (OPENQ4_SWIFT_MAIN=1).
 *
 * Adapted from rebelancap/openQ4-ios.
 */
#import "openq4_host_view_controller.h"

#import <GameController/GameController.h>
#include <unistd.h>

#import "../shell/openq4_apple_blackbox.h"

extern void SDL_SetMainReady(void);
extern int OpenQ4_Apple_InitAndStartEngine(int argc, char **argv);
extern void OpenQ4_SetEngineRunning(_Bool running);

static BOOL g_openq4VisionBooted = NO;

@interface OpenQ4HostViewController ()
@property (nonatomic, assign) BOOL geometryLocked;
@end

@implementation OpenQ4HostViewController

- (void)loadView {
	self.view = [[UIView alloc] initWithFrame:CGRectZero];
	self.view.backgroundColor = UIColor.blackColor;
}

- (void)viewDidAppear:(BOOL)animated {
	[super viewDidAppear:animated];
	[self lockWindowAspect];

	if (g_openq4VisionBooted) {
		return;
	}
	g_openq4VisionBooted = YES;

	// Boot one run-loop hop after viewDidAppear so the foreground UIWindowScene
	// is active when SDL_CreateWindow queries it.
	dispatch_async(dispatch_get_main_queue(), ^{
		const char *bundlePath = NSBundle.mainBundle.bundlePath.fileSystemRepresentation;
		if (bundlePath != NULL && chdir(bundlePath) == 0) {
			OpenQ4_Apple_BlackBoxLog("visionOS: chdir -> %s", bundlePath);
		} else {
			OpenQ4_Apple_BlackBoxLog("visionOS: chdir to app bundle failed");
		}

		SDL_SetMainReady();
		static char fallbackArg0[] = "openQ4";
		char *arg0 = (char *)NSBundle.mainBundle.executablePath.fileSystemRepresentation;
		if (arg0 == NULL || arg0[0] == '\0') {
			arg0 = fallbackArg0;
		}
		char *argv[] = { arg0, NULL };
		const int rc = OpenQ4_Apple_InitAndStartEngine(1, argv);
		OpenQ4_Apple_BlackBoxLog("visionOS: engine started (rc=%d)", rc);
		if (rc == 0) {
			OpenQ4_SetEngineRunning(true);
		}
		[self reportGameControllerInteraction];
	});
}

- (void)lockWindowAspect {
	if (self.geometryLocked) {
		return;
	}
	UIWindowScene *ws = self.view.window.windowScene;
	if (ws == nil) {
		return;
	}
	self.geometryLocked = YES;

	UIWindowSceneGeometryPreferencesVision *geo =
		[[UIWindowSceneGeometryPreferencesVision alloc] init];
	geo.resizingRestrictions = UIWindowSceneResizingRestrictionsUniform;
	[ws requestGeometryUpdateWithPreferences:geo errorHandler:^(NSError *error) {
		OpenQ4_Apple_BlackBoxLog("visionOS: uniform aspect lock refused: %s",
								 error.localizedDescription.UTF8String);
	}];
}

- (void)reportGameControllerInteraction {
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3.0 * NSEC_PER_SEC)),
				   dispatch_get_main_queue(), ^{
		int interactions = 0;
		for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
			if (![scene isKindOfClass:UIWindowScene.class]) {
				continue;
			}
			for (UIWindow *w in ((UIWindowScene *)scene).windows) {
				for (id<UIInteraction> i in w.interactions) {
					if ([i isKindOfClass:GCEventInteraction.class]) {
						interactions++;
					}
				}
			}
		}
		OpenQ4_Apple_BlackBoxLog("visionOS: GCEventInteraction count=%d controllers=%lu",
								 interactions, (unsigned long)GCController.controllers.count);
	});
}

@end
