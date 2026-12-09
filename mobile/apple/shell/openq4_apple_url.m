// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * openq4:// deep-link handler for iOS, iPadOS, and visionOS.
 *
 * URL validation and routing are delegated to openq4::apple::ParseDeepLinkURL
 * (src/sys/macos/AppleMobileCore.h) so all builds enforce the exact same
 * injection-safe allowlist (no arbitrary console execution route).
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import "../compat/openq4_apple_compat.h"
#include "openq4_apple_blackbox.h"
#include "openq4_apple_bridge.h"
#include "openq4_apple_mods.h"
#include "openq4_apple_url.h"

#include <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum openq4AppleDeepLinkKind_e {
	OPENQ4_APPLE_LINK_INVALID = 0,
	OPENQ4_APPLE_LINK_OPEN_APP = 1,
	OPENQ4_APPLE_LINK_CONTINUE = 2,
	OPENQ4_APPLE_LINK_LOAD_MAP = 3,
	OPENQ4_APPLE_LINK_CONNECT = 4,
	OPENQ4_APPLE_LINK_SELECT_MOD = 5,
} openq4AppleDeepLinkKind_t;

extern int OpenQ4_Apple_CoreParseURL(
	const char *url,
	char *outArg,
	size_t outArgSize);

#define OPENQ4_URL_MAX_PENDING 8

static pthread_mutex_t g_urlLock = PTHREAD_MUTEX_INITIALIZER;
static char *g_urlPending[OPENQ4_URL_MAX_PENDING];
static int g_urlPendingCount = 0;
static atomic_bool g_engineReadyForURLs = false;

static void URLFlush(void) {
	if (!atomic_load(&g_engineReadyForURLs)) {
		return;
	}
	char *ready[OPENQ4_URL_MAX_PENDING];
	int count = 0;

	pthread_mutex_lock(&g_urlLock);
	for (int i = 0; i < g_urlPendingCount; ++i) {
		ready[count++] = g_urlPending[i];
	}
	g_urlPendingCount = 0;
	pthread_mutex_unlock(&g_urlLock);

	for (int i = 0; i < count; ++i) {
		OpenQ4_Apple_BlackBoxLog("url: executing '%s'", ready[i]);
		OpenQ4_Apple_QueueConsoleCommand(ready[i]);
		free(ready[i]);
	}
}

static void URLQueueCommand(const char *cmd) {
	if (cmd == NULL || cmd[0] == '\0') {
		return;
	}
	pthread_mutex_lock(&g_urlLock);
	if (g_urlPendingCount < OPENQ4_URL_MAX_PENDING) {
		g_urlPending[g_urlPendingCount++] = strdup(cmd);
	}
	pthread_mutex_unlock(&g_urlLock);
	URLFlush();
}

void OpenQ4_Apple_MarkEngineReadyForURLs(void) {
	atomic_store(&g_engineReadyForURLs, true);
	URLFlush();
}

void OpenQ4_Apple_DrainPendingURLs(void) {
	if (g_urlPendingCount == 0) {
		return;
	}
	URLFlush();
}

void OpenQ4_Apple_HandleURL(const char *urlStr) {
	if (urlStr == NULL || urlStr[0] == '\0') {
		return;
	}
	char arg[256];
	arg[0] = '\0';
	const openq4AppleDeepLinkKind_t kind =
		(openq4AppleDeepLinkKind_t)OpenQ4_Apple_CoreParseURL(urlStr, arg, sizeof(arg));
	switch (kind) {
		case OPENQ4_APPLE_LINK_OPEN_APP:
			OpenQ4_Apple_BlackBoxLog("url: open app");
			return;
		case OPENQ4_APPLE_LINK_CONTINUE:
			OpenQ4_Apple_BlackBoxLog("url: continue -> loadNewestGame");
			URLQueueCommand("loadNewestGame");
			return;
		case OPENQ4_APPLE_LINK_LOAD_MAP: {
			char cmd[320];
			snprintf(cmd, sizeof(cmd), "map %s", arg);
			OpenQ4_Apple_BlackBoxLog("url: %s", cmd);
			URLQueueCommand(cmd);
			return;
		}
		case OPENQ4_APPLE_LINK_CONNECT: {
			char cmd[320];
			snprintf(cmd, sizeof(cmd), "connect %s", arg);
			OpenQ4_Apple_BlackBoxLog("url: %s", cmd);
			URLQueueCommand(cmd);
			return;
		}
		case OPENQ4_APPLE_LINK_SELECT_MOD:
			OpenQ4_Apple_BlackBoxLog("url: select mod '%s' for next launch", arg);
			(void)OpenQ4_Apple_SetActiveMod(arg);
			return;
		case OPENQ4_APPLE_LINK_INVALID:
		default:
			OpenQ4_Apple_BlackBoxLog("url: rejected '%s'", urlStr);
			return;
	}
}

#if !TARGET_OS_VISION

static BOOL (*g_origOpenURL)(id, SEL, UIApplication *, NSURL *, NSDictionary *);
static BOOL (*g_origDidFinishLaunching)(id, SEL, UIApplication *, NSDictionary *);
static void (*g_origSceneOpenURLContexts)(id, SEL, UIScene *, NSSet *);
static void (*g_origSceneWillConnect)(id, SEL, UIScene *, UISceneSession *, UISceneConnectionOptions *);

static BOOL OpenQ4_SwizzledOpenURL(
	id self, SEL _cmd, UIApplication *app, NSURL *url, NSDictionary *opts) {
	if (url != nil) {
		OpenQ4_Apple_HandleURL(url.absoluteString.UTF8String);
	}
	return g_origOpenURL ? g_origOpenURL(self, _cmd, app, url, opts) : YES;
}

static BOOL OpenQ4_SwizzledDidFinishLaunching(
	id self, SEL _cmd, UIApplication *app, NSDictionary *options) {
	NSURL *url = options[UIApplicationLaunchOptionsURLKey];
	if (url != nil) {
		OpenQ4_Apple_HandleURL(url.absoluteString.UTF8String);
	}
	return g_origDidFinishLaunching ? g_origDidFinishLaunching(self, _cmd, app, options) : YES;
}

static void OpenQ4_SwizzledSceneOpenURLContexts(
	id self, SEL _cmd, UIScene *scene, NSSet *contexts) {
	for (UIOpenURLContext *ctx in contexts) {
		OpenQ4_Apple_HandleURL(ctx.URL.absoluteString.UTF8String);
	}
	if (g_origSceneOpenURLContexts != NULL) {
		g_origSceneOpenURLContexts(self, _cmd, scene, contexts);
	}
}

static void OpenQ4_SwizzledSceneWillConnect(
	id self, SEL _cmd, UIScene *scene, UISceneSession *session, UISceneConnectionOptions *options) {
	for (UIOpenURLContext *ctx in options.URLContexts) {
		OpenQ4_Apple_HandleURL(ctx.URL.absoluteString.UTF8String);
	}
	if (g_origSceneWillConnect != NULL) {
		g_origSceneWillConnect(self, _cmd, scene, session, options);
	}
}

static IMP OpenQ4_SwizzleIfPresent(Class cls, SEL sel, IMP replacement) {
	if (cls == Nil) {
		return NULL;
	}
	Method m = class_getInstanceMethod(cls, sel);
	if (m == NULL) {
		return NULL;
	}
	IMP orig = method_getImplementation(m);
	method_setImplementation(m, replacement);
	return orig;
}

void OpenQ4_Apple_InstallURLHandler(void) {
	static int installed = 0;
	if (installed) {
		return;
	}
	installed = 1;

	Class appCls = objc_getClass("SDLUIKitDelegate");
	Class shimCls = objc_getClass("SDLUIKitSceneShim");
	Class sceneCls = shimCls ?: objc_getClass("SDLUIKitSceneDelegate");

	g_origOpenURL = (BOOL (*)(id, SEL, UIApplication *, NSURL *, NSDictionary *))
		OpenQ4_SwizzleIfPresent(appCls, @selector(application:openURL:options:),
								(IMP)OpenQ4_SwizzledOpenURL);
	g_origDidFinishLaunching = (BOOL (*)(id, SEL, UIApplication *, NSDictionary *))
		OpenQ4_SwizzleIfPresent(appCls, @selector(application:didFinishLaunchingWithOptions:),
								(IMP)OpenQ4_SwizzledDidFinishLaunching);
	g_origSceneOpenURLContexts = (void (*)(id, SEL, UIScene *, NSSet *))
		OpenQ4_SwizzleIfPresent(sceneCls, @selector(scene:openURLContexts:),
								(IMP)OpenQ4_SwizzledSceneOpenURLContexts);
	g_origSceneWillConnect = (void (*)(id, SEL, UIScene *, UISceneSession *, UISceneConnectionOptions *))
		OpenQ4_SwizzleIfPresent(sceneCls, @selector(scene:willConnectToSession:options:),
								(IMP)OpenQ4_SwizzledSceneWillConnect);

	if (sceneCls != Nil &&
		class_getInstanceMethod(sceneCls, @selector(application:openURL:options:)) == NULL) {
		class_addMethod(sceneCls, @selector(application:openURL:options:),
						(IMP)OpenQ4_SwizzledOpenURL, "B@:@@@");
	}
}

void OpenQ4_Apple_ReportURLHandler(void) {
	id delegate = UIApplication.sharedApplication.delegate;
	Class dcls = delegate ? object_getClass(delegate) : Nil;
	OpenQ4_Apple_BlackBoxLog("url: delegate=%s pending=%d",
							 dcls ? class_getName(dcls) : "(none)", g_urlPendingCount);
}

__attribute__((constructor))
static void OpenQ4_Apple_InstallURLHandlerAtLoad(void) {
	OpenQ4_Apple_InstallURLHandler();
}

#else /* TARGET_OS_VISION */

void OpenQ4_Apple_InstallURLHandler(void) {}

void OpenQ4_Apple_ReportURLHandler(void) {
	OpenQ4_Apple_BlackBoxLog("url: visionOS SwiftUI .onOpenURL pending=%d", g_urlPendingCount);
}

#endif
