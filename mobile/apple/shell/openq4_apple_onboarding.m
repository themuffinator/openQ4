// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * First-run retail Quake 4 1.4.2 asset onboarding for iOS, iPadOS, and visionOS.
 *
 * Adapted from rebelancap/openQ4-ios with classification delegated to
 * src/sys/macos/AppleMobileCore.h (openq4::apple::ClassifyRetailQ4BaseFiles).
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import "../compat/openq4_apple_compat.h"
#include "openq4_apple_blackbox.h"
#include "openq4_apple_loc.h"
#include "openq4_apple_mods.h"
#include "openq4_apple_onboarding.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void OpenQ4_Apple_CoreClassifyQ4Base(
	const char *const *fileNames,
	int fileCount,
	openq4AppleAssetReport_t *outReport);

static NSString *const kImportCompleteMarker = @".import-complete";
static UIView *g_loadingOverlay = nil;

const char *OpenQ4_Apple_DocumentsPath(void) {
	static char cached[1024];
	if (cached[0] != '\0') {
		return cached;
	}
	@autoreleasepool {
		NSArray<NSString *> *paths =
			NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
		if (paths.count == 0) {
			return "";
		}
		snprintf(cached, sizeof(cached), "%s", paths.firstObject.fileSystemRepresentation);
	}
	return cached;
}

static NSString *OpenQ4_DocumentsDir(void) {
	return [NSString stringWithUTF8String:OpenQ4_Apple_DocumentsPath()];
}

static NSString *OpenQ4_Q4BaseDir(void) {
	return [OpenQ4_DocumentsDir() stringByAppendingPathComponent:@"q4base"];
}

static NSString *OpenQ4_ImportStagingDir(void) {
	NSArray<NSString *> *paths =
		NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
	NSString *base = paths.firstObject
		?: [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support"];
	return [base stringByAppendingPathComponent:@"openq4-import"];
}

// Schedule work on the main run loop rather than dispatch_get_main_queue().
// On visionOS the SwiftUI host starts engine init from a main-queue block, so
// pumping NSDefaultRunLoopMode services UI updates without serial-queue deadlock.
static void OpenQ4_OnMainRunLoop(void (^block)(void)) {
	if (NSThread.isMainThread) {
		block();
		return;
	}
	NSBlockOperation *op = [NSBlockOperation blockOperationWithBlock:block];
	[op performSelectorOnMainThread:@selector(start)
						 withObject:nil
					  waitUntilDone:NO
							  modes:@[ NSDefaultRunLoopMode ]];
}

static NSString *OpenQ4_ChildIgnoringCase(NSString *dir, NSString *name) {
	for (NSString *entry in [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:NULL]) {
		if ([entry caseInsensitiveCompare:name] == NSOrderedSame) {
			return [dir stringByAppendingPathComponent:entry];
		}
	}
	return nil;
}

static int OpenQ4_NormalizeQ4BaseInDocuments(void) {
	NSFileManager *fm = NSFileManager.defaultManager;
	NSString *q4base = OpenQ4_Q4BaseDir();
	int renamed = 0;

	if (![fm fileExistsAtPath:q4base]) {
		NSString *found = OpenQ4_ChildIgnoringCase(OpenQ4_DocumentsDir(), @"q4base");
		if (found != nil && [fm moveItemAtPath:found toPath:q4base error:NULL]) {
			OpenQ4_Apple_BlackBoxLog("onboarding: renamed '%s' -> 'q4base'",
									 found.lastPathComponent.UTF8String);
			renamed++;
		}
	}
	for (NSString *entry in [fm contentsOfDirectoryAtPath:q4base error:NULL]) {
		NSString *lower = entry.lowercaseString;
		if ([lower isEqualToString:entry] || ![lower.pathExtension isEqualToString:@"pk4"]) {
			continue;
		}
		NSString *dst = [q4base stringByAppendingPathComponent:lower];
		if ([fm fileExistsAtPath:dst]) {
			OpenQ4_Apple_BlackBoxLog("onboarding: case collision '%s' vs '%s'",
									 entry.UTF8String, lower.UTF8String);
			continue;
		}
		if ([fm moveItemAtPath:[q4base stringByAppendingPathComponent:entry] toPath:dst error:NULL]) {
			renamed++;
		}
	}
	return renamed;
}

static BOOL OpenQ4_CommitStagedImport(NSString *staging) {
	NSFileManager *fm = NSFileManager.defaultManager;
	NSString *dest = OpenQ4_Q4BaseDir();
	[fm createDirectoryAtPath:dest withIntermediateDirectories:YES attributes:nil error:NULL];

	int moved = 0;
	for (NSString *entry in [fm contentsOfDirectoryAtPath:staging error:NULL]) {
		if ([entry isEqualToString:kImportCompleteMarker]) {
			continue;
		}
		NSString *from = [staging stringByAppendingPathComponent:entry];
		NSString *to = [dest stringByAppendingPathComponent:entry];
		if (rename(from.fileSystemRepresentation, to.fileSystemRepresentation) != 0) {
			OpenQ4_Apple_BlackBoxLog("onboarding: rename failed on %s (%s)",
									 entry.UTF8String, strerror(errno));
			return NO;
		}
		moved++;
	}
	[fm removeItemAtPath:staging error:NULL];
	OpenQ4_Apple_BlackBoxLog("onboarding: committed staged import (%d pak files)", moved);
	return YES;
}

static BOOL OpenQ4_RecoverInterruptedImport(void) {
	NSFileManager *fm = NSFileManager.defaultManager;
	NSString *staging = OpenQ4_ImportStagingDir();
	if (![fm fileExistsAtPath:staging]) {
		return NO;
	}
	NSString *marker = [staging stringByAppendingPathComponent:kImportCompleteMarker];
	if ([fm fileExistsAtPath:marker]) {
		OpenQ4_Apple_BlackBoxLog("onboarding: completing interrupted staged move");
		(void)OpenQ4_CommitStagedImport(staging);
		return NO;
	}
	[fm removeItemAtPath:staging error:NULL];
	OpenQ4_Apple_BlackBoxLog("onboarding: discarded partial interrupted import");
	return YES;
}

static BOOL OpenQ4_CopyFileWithProgress(
	NSString *from,
	NSString *to,
	void (^progress)(unsigned long long delta),
	NSString **outError) {
	const int inFd = open(from.fileSystemRepresentation, O_RDONLY);
	if (inFd < 0) {
		*outError = [NSString stringWithUTF8String:strerror(errno)];
		return NO;
	}
	const int outFd = open(to.fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (outFd < 0) {
		*outError = [NSString stringWithUTF8String:strerror(errno)];
		close(inFd);
		return NO;
	}

	const size_t kChunkBytes = 8u << 20;
	char *buf = (char *)malloc(kChunkBytes);
	BOOL ok = (buf != NULL);
	if (!ok) {
		*outError = @"out of memory";
	}
	while (ok) {
		const ssize_t n = read(inFd, buf, kChunkBytes);
		if (n == 0) {
			break;
		}
		if (n < 0) {
			if (errno == EINTR) {
				continue;
			}
			*outError = [NSString stringWithUTF8String:strerror(errno)];
			ok = NO;
			break;
		}
		ssize_t written = 0;
		while (written < n) {
			const ssize_t w = write(outFd, buf + written, (size_t)(n - written));
			if (w < 0) {
				if (errno == EINTR) {
					continue;
				}
				*outError = [NSString stringWithUTF8String:strerror(errno)];
				ok = NO;
				break;
			}
			written += w;
		}
		if (ok && progress != nil) {
			progress((unsigned long long)n);
		}
	}
	free(buf);
	close(inFd);
	if (close(outFd) != 0 && ok) {
		*outError = [NSString stringWithUTF8String:strerror(errno)];
		ok = NO;
	}
	return ok;
}

static openq4AppleAssetReport_t OpenQ4_ClassifyDir(NSString *dir) {
	openq4AppleAssetReport_t report;
	memset(&report, 0, sizeof(report));
	report.requiredOfficialPaks = 22;

	NSArray<NSString *> *entries = [NSFileManager.defaultManager contentsOfDirectoryAtPath:dir error:NULL];
	if (entries == nil || entries.count == 0) {
		report.state = OPENQ4_APPLE_ASSET_EMPTY;
		return report;
	}

	const int count = (int)entries.count;
	const char **names = (const char **)calloc((size_t)count, sizeof(const char *));
	if (names == NULL) {
		report.state = OPENQ4_APPLE_ASSET_EMPTY;
		return report;
	}
	for (int i = 0; i < count; ++i) {
		names[i] = entries[i].UTF8String;
	}
	OpenQ4_Apple_CoreClassifyQ4Base(names, count, &report);
	free(names);
	return report;
}

static NSString *OpenQ4_FormatAssetVerdict(const openq4AppleAssetReport_t *report) {
	switch (report->state) {
		case OPENQ4_APPLE_ASSET_READY:
			return report->hasLanguageZpak
				? OpenQ4_L(@"onboarding.ready_with_lang")
				: OpenQ4_L(@"onboarding.ready");
		case OPENQ4_APPLE_ASSET_UNPATCHED_10:
			return [NSString stringWithFormat:OpenQ4_L(@"onboarding.unpatched"),
					report->foundOfficialPaks, report->requiredOfficialPaks,
					[NSString stringWithUTF8String:report->missingSummary]];
		case OPENQ4_APPLE_ASSET_INCOMPLETE:
			return [NSString stringWithFormat:OpenQ4_L(@"onboarding.incomplete"),
					report->foundOfficialPaks, report->requiredOfficialPaks,
					[NSString stringWithUTF8String:report->missingSummary]];
		case OPENQ4_APPLE_ASSET_CASE_COLLISION:
			return [NSString stringWithFormat:OpenQ4_L(@"onboarding.case_collision"),
					[NSString stringWithUTF8String:report->collisionSummary]];
		case OPENQ4_APPLE_ASSET_EMPTY:
		default:
			return OpenQ4_L(@"onboarding.empty");
	}
}

static BOOL OpenQ4_GameDataReady(NSString **outVerdict) {
	if (outVerdict != NULL) {
		*outVerdict = nil;
	}
	NSString *dir = OpenQ4_Q4BaseDir();
	if (![NSFileManager.defaultManager fileExistsAtPath:dir]) {
		return NO;
	}
	const openq4AppleAssetReport_t report = OpenQ4_ClassifyDir(dir);
	if (report.state == OPENQ4_APPLE_ASSET_READY) {
		return YES;
	}
	if (outVerdict != NULL && report.state != OPENQ4_APPLE_ASSET_EMPTY) {
		*outVerdict = OpenQ4_FormatAssetVerdict(&report);
	}
	return NO;
}

@interface OpenQ4AppleOnboardingVC : UIViewController <UIDocumentPickerDelegate>
@property (nonatomic, strong) UILabel *titleLabel;
@property (nonatomic, strong) UILabel *statusLabel;
@property (nonatomic, strong) UIProgressView *progressView;
@property (nonatomic, strong) UIButton *startButton;
@property (nonatomic, strong) UIButton *chooseButton;
@property (nonatomic, strong) UIButton *recheckButton;
@property (nonatomic, copy) NSString *launchNote;
@property (nonatomic, assign) BOOL finished;
@end

@implementation OpenQ4AppleOnboardingVC

- (void)viewDidLoad {
	[super viewDidLoad];
	self.view.backgroundColor = UIColor.blackColor;

	self.titleLabel = [UILabel new];
	self.titleLabel.text = OpenQ4_L(@"onboarding.title");
	self.titleLabel.font = [UIFont systemFontOfSize:34 weight:UIFontWeightBold];
	self.titleLabel.textColor = [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:1.0];
	self.titleLabel.textAlignment = NSTextAlignmentCenter;

	self.statusLabel = [UILabel new];
	NSString *intro = OpenQ4_L(@"onboarding.intro");
	self.statusLabel.text = self.launchNote.length > 0
		? [NSString stringWithFormat:@"%@\n\n%@", intro, self.launchNote]
		: intro;
	self.statusLabel.numberOfLines = 0;
	self.statusLabel.adjustsFontSizeToFitWidth = YES;
	self.statusLabel.minimumScaleFactor = 0.6;
	self.statusLabel.textColor = UIColor.whiteColor;
	self.statusLabel.font = [UIFont systemFontOfSize:16];
	self.statusLabel.textAlignment = NSTextAlignmentCenter;

	self.progressView = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
	self.progressView.hidden = YES;

	// Separate start button so visionOS never has to re-layout a retitled UIButton.
	self.startButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.startButton.titleLabel.font = [UIFont systemFontOfSize:22 weight:UIFontWeightBold];
	OpenQ4_Apple_SetButtonTitle(self.startButton, OpenQ4_L(@"onboarding.start"));
	self.startButton.tintColor = [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:1.0];
	[self.startButton setTitleColor:self.startButton.tintColor forState:UIControlStateNormal];
	self.startButton.backgroundColor = [UIColor colorWithWhite:0.16 alpha:1.0];
	self.startButton.layer.cornerRadius = 12;
	self.startButton.hidden = YES;
	[self.startButton addTarget:self action:@selector(startTapped)
			   forControlEvents:UIControlEventTouchUpInside];

	self.chooseButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.chooseButton.titleLabel.font = [UIFont systemFontOfSize:20 weight:UIFontWeightSemibold];
	OpenQ4_Apple_SetButtonTitle(self.chooseButton, OpenQ4_L(@"onboarding.choose_folder"));
	self.chooseButton.backgroundColor = [UIColor colorWithWhite:0.16 alpha:1.0];
	self.chooseButton.layer.cornerRadius = 12;
	[self.chooseButton addTarget:self action:@selector(chooseTapped)
				forControlEvents:UIControlEventTouchUpInside];

	self.recheckButton = [UIButton buttonWithType:UIButtonTypeSystem];
	self.recheckButton.titleLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightMedium];
	OpenQ4_Apple_SetButtonTitle(self.recheckButton, OpenQ4_L(@"onboarding.check_again"));
	self.recheckButton.backgroundColor = [UIColor colorWithWhite:0.12 alpha:1.0];
	self.recheckButton.layer.cornerRadius = 12;
	[self.recheckButton addTarget:self action:@selector(recheckTapped)
				 forControlEvents:UIControlEventTouchUpInside];

	UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[
		self.titleLabel, self.statusLabel, self.progressView,
		self.startButton, self.chooseButton, self.recheckButton,
	]];
	stack.axis = UILayoutConstraintAxisVertical;
#if TARGET_OS_VISION
	stack.spacing = 24;
#else
	const CGFloat shortSide = MIN(UIScreen.mainScreen.bounds.size.width,
								  UIScreen.mainScreen.bounds.size.height);
	stack.spacing = (shortSide < 500.0) ? 12.0 : 24.0;
#endif
	stack.alignment = UIStackViewAlignmentFill;
	stack.translatesAutoresizingMaskIntoConstraints = NO;
	[self.statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow
													   forAxis:UILayoutConstraintAxisVertical];
	[self.view addSubview:stack];

	[NSLayoutConstraint activateConstraints:@[
		[stack.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
		[stack.topAnchor constraintGreaterThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:8],
		[stack.bottomAnchor constraintLessThanOrEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-8],
		[stack.leadingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.leadingAnchor constant:40],
		[stack.trailingAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.trailingAnchor constant:-40],
		[self.startButton.heightAnchor constraintEqualToConstant:58],
		[self.chooseButton.heightAnchor constraintEqualToConstant:54],
		[self.recheckButton.heightAnchor constraintEqualToConstant:48],
	]];
}

- (void)startTapped {
	self.finished = YES;
}

- (void)chooseTapped {
	UIDocumentPickerViewController *picker =
		[[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeFolder ]];
	picker.delegate = self;
	picker.allowsMultipleSelection = NO;
	[self presentViewController:picker animated:YES completion:nil];
}

- (void)recheckTapped {
	(void)OpenQ4_NormalizeQ4BaseInDocuments();
	NSString *verdict = nil;
	if (OpenQ4_GameDataReady(&verdict)) {
		self.statusLabel.text = OpenQ4_L(@"onboarding.ready");
		self.startButton.hidden = NO;
	} else {
		self.statusLabel.text = verdict ?: OpenQ4_L(@"onboarding.empty");
	}
}

- (void)documentPicker:(UIDocumentPickerViewController *)controller
didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
	(void)controller;
	NSURL *picked = urls.firstObject;
	if (picked == nil) {
		return;
	}
	self.chooseButton.enabled = NO;
	self.recheckButton.enabled = NO;
	self.progressView.hidden = NO;
	self.progressView.progress = 0.0f;
	[self importFromURL:picked];
}

- (void)importFromURL:(NSURL *)sourceURL {
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		@autoreleasepool {
			const BOOL scoped = [sourceURL startAccessingSecurityScopedResource];
			NSFileManager *fm = NSFileManager.defaultManager;
			void (^finishWithError)(NSString *) = ^(NSString *msg) {
				OpenQ4_OnMainRunLoop(^{
					self.statusLabel.text = msg;
					self.progressView.hidden = YES;
					self.chooseButton.enabled = YES;
					self.recheckButton.enabled = YES;
				});
				if (scoped) {
					[sourceURL stopAccessingSecurityScopedResource];
				}
			};

			NSString *src = sourceURL.path;
			if ([src.lastPathComponent caseInsensitiveCompare:@"q4base"] != NSOrderedSame) {
				NSString *inner = OpenQ4_ChildIgnoringCase(src, @"q4base");
				if (inner != nil) {
					src = inner;
				}
			}

			NSString *srcReal = src.stringByResolvingSymlinksInPath.stringByStandardizingPath;
			NSString *ownReal = OpenQ4_Q4BaseDir().stringByResolvingSymlinksInPath.stringByStandardizingPath;
			if ([srcReal caseInsensitiveCompare:ownReal] == NSOrderedSame) {
				if (scoped) {
					[sourceURL stopAccessingSecurityScopedResource];
				}
				OpenQ4_OnMainRunLoop(^{
					self.progressView.hidden = YES;
					self.chooseButton.enabled = YES;
					self.recheckButton.enabled = YES;
					[self recheckTapped];
				});
				return;
			}

			const openq4AppleAssetReport_t preflight = OpenQ4_ClassifyDir(src);
			if (preflight.state != OPENQ4_APPLE_ASSET_READY) {
				finishWithError(OpenQ4_FormatAssetVerdict(&preflight));
				return;
			}

			NSArray<NSString *> *entries = [fm contentsOfDirectoryAtPath:src error:NULL];
			NSMutableArray<NSString *> *paks = [NSMutableArray array];
			unsigned long long totalBytes = 0;
			for (NSString *entry in entries) {
				NSString *lower = entry.lowercaseString;
				if (![lower.pathExtension isEqualToString:@"pk4"] || [lower hasPrefix:@"game"]) {
					continue;
				}
				[paks addObject:entry];
				totalBytes += [fm attributesOfItemAtPath:[src stringByAppendingPathComponent:entry]
												   error:NULL].fileSize;
			}

			NSNumber *freeBytes = nil;
			[[NSURL fileURLWithPath:OpenQ4_DocumentsDir()]
				getResourceValue:&freeBytes
						  forKey:NSURLVolumeAvailableCapacityForImportantUsageKey
						   error:NULL];
			const unsigned long long margin = 256ull << 20;
			if (freeBytes != nil && freeBytes.unsignedLongLongValue < totalBytes + margin) {
				NSString *msg = [NSString stringWithFormat:OpenQ4_L(@"onboarding.low_space"),
					(totalBytes + margin) / 1073741824.0,
					freeBytes.unsignedLongLongValue / 1073741824.0];
				finishWithError(msg);
				return;
			}

			NSString *staging = OpenQ4_ImportStagingDir();
			[fm removeItemAtPath:staging error:NULL];
			if (![fm createDirectoryAtPath:staging withIntermediateDirectories:YES attributes:nil error:NULL]) {
				finishWithError(OpenQ4_L(@"onboarding.copy_failed"));
				return;
			}

			__block unsigned long long copied = 0;
			__block CFAbsoluteTime lastUpdate = 0.0;
			for (NSString *entry in paks) {
				@autoreleasepool {
					NSString *from = [src stringByAppendingPathComponent:entry];
					NSString *lower = entry.lowercaseString;
					NSString *to = [staging stringByAppendingPathComponent:lower];
					NSString *err = nil;
					const BOOL ok = OpenQ4_CopyFileWithProgress(from, to, ^(unsigned long long delta) {
						copied += delta;
						const CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
						if (now - lastUpdate < 0.1 && copied < totalBytes) {
							return;
						}
						lastUpdate = now;
						const double frac = totalBytes > 0 ? (double)copied / (double)totalBytes : 1.0;
						const unsigned long long done = copied;
						OpenQ4_OnMainRunLoop(^{
							self.progressView.progress = (float)frac;
							self.statusLabel.text = [NSString stringWithFormat:OpenQ4_L(@"onboarding.copying"),
								lower, done / 1073741824.0, totalBytes / 1073741824.0];
						});
					}, &err);
					const unsigned long long want = [fm attributesOfItemAtPath:from error:NULL].fileSize;
					const unsigned long long got = [fm attributesOfItemAtPath:to error:NULL].fileSize;
					if (!ok || want != got) {
						[fm removeItemAtPath:staging error:NULL];
						finishWithError([NSString stringWithFormat:OpenQ4_L(@"onboarding.copy_failed_file"),
							entry, err ?: @"size mismatch"]);
						return;
					}
				}
			}
			if (scoped) {
				[sourceURL stopAccessingSecurityScopedResource];
			}

			[@"" writeToFile:[staging stringByAppendingPathComponent:kImportCompleteMarker]
				  atomically:YES
					encoding:NSUTF8StringEncoding
					   error:NULL];
			const BOOL committed = OpenQ4_CommitStagedImport(staging);
			const openq4AppleAssetReport_t post = OpenQ4_ClassifyDir(OpenQ4_Q4BaseDir());
			const BOOL ready = committed && (post.state == OPENQ4_APPLE_ASSET_READY);
			NSString *finalMsg = ready ? OpenQ4_FormatAssetVerdict(&post)
									   : OpenQ4_L(@"onboarding.copy_failed");
			OpenQ4_OnMainRunLoop(^{
				self.progressView.hidden = YES;
				self.chooseButton.enabled = YES;
				self.recheckButton.enabled = YES;
				self.statusLabel.text = finalMsg;
				if (ready) {
					self.startButton.hidden = NO;
				}
			});
		}
	});
}

@end

static void OpenQ4_AppendStartupArgs(int *ioArgc, char ***ioArgv) {
	if (ioArgc == NULL || ioArgv == NULL) {
		return;
	}
	int extraCount = 0;
	const char *const *extra = OpenQ4_Apple_BuildModStartupArgs(&extraCount);
	if (extra == NULL || extraCount <= 0) {
		return;
	}
	static char **mergedArgv = NULL;
	static int mergedCount = 0;
	for (int i = 0; i < mergedCount; ++i) {
		free(mergedArgv[i]);
	}
	free(mergedArgv);

	const int baseCount = *ioArgc;
	mergedCount = baseCount + extraCount;
	mergedArgv = (char **)calloc((size_t)mergedCount + 1u, sizeof(char *));
	if (mergedArgv == NULL) {
		mergedCount = 0;
		return;
	}
	for (int i = 0; i < baseCount; ++i) {
		mergedArgv[i] = strdup((*ioArgv)[i] ? (*ioArgv)[i] : "");
	}
	for (int i = 0; i < extraCount; ++i) {
		mergedArgv[baseCount + i] = strdup(extra[i] ? extra[i] : "");
	}
	*ioArgc = mergedCount;
	*ioArgv = mergedArgv;
}

bool OpenQ4_Apple_WaitForOnboarding(int *ioArgc, char ***ioArgv) {
	@autoreleasepool {
		const BOOL recoveredPartial = OpenQ4_RecoverInterruptedImport();
		(void)OpenQ4_NormalizeQ4BaseInDocuments();
		OpenQ4_Apple_NormalizeModFolders();

		NSString *verdict = nil;
		if (!OpenQ4_GameDataReady(&verdict)) {
			OpenQ4AppleOnboardingVC *vc = [OpenQ4AppleOnboardingVC new];
			if (recoveredPartial) {
				vc.launchNote = OpenQ4_L(@"onboarding.recovered_interrupted");
			} else if (verdict != nil) {
				vc.launchNote = verdict;
			}

			UIWindowScene *scene = OpenQ4_Apple_ActiveWindowScene();
			UIWindow *window = scene != nil
				? [[UIWindow alloc] initWithWindowScene:scene]
				: [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 800, 600)];
			window.rootViewController = vc;
			[window makeKeyAndVisible];

			while (!vc.finished) {
				[[NSRunLoop mainRunLoop] runMode:NSDefaultRunLoopMode
									  beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
			}
			window.hidden = YES;
			window.rootViewController = nil;
		}

		OpenQ4_AppendStartupArgs(ioArgc, ioArgv);
		OpenQ4_Apple_ShowStartupLoadingOverlay();
		return true;
	}
}

void OpenQ4_Apple_ShowStartupLoadingOverlay(void) {
	OpenQ4_OnMainRunLoop(^{
		if (g_loadingOverlay != nil) {
			return;
		}
		UIWindowScene *scene = OpenQ4_Apple_ActiveWindowScene();
		UIWindow *window = scene.windows.firstObject;
		if (window == nil) {
			return;
		}
		UIView *overlay = [[UIView alloc] initWithFrame:window.bounds];
		overlay.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
		overlay.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.88];

		UIActivityIndicatorView *spinner =
			[[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleLarge];
		spinner.color = [UIColor colorWithRed:0.62 green:0.80 blue:0.20 alpha:1.0];
		[spinner startAnimating];

		UILabel *label = [UILabel new];
		label.text = OpenQ4_L(@"loading.initializing");
		label.textColor = UIColor.whiteColor;
		label.font = [UIFont systemFontOfSize:17 weight:UIFontWeightMedium];
		label.textAlignment = NSTextAlignmentCenter;

		UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[ spinner, label ]];
		stack.axis = UILayoutConstraintAxisVertical;
		stack.alignment = UIStackViewAlignmentCenter;
		stack.spacing = 14;
		stack.translatesAutoresizingMaskIntoConstraints = NO;
		[overlay addSubview:stack];
		[NSLayoutConstraint activateConstraints:@[
			[stack.centerXAnchor constraintEqualToAnchor:overlay.centerXAnchor],
			[stack.centerYAnchor constraintEqualToAnchor:overlay.centerYAnchor],
		]];

		[window addSubview:overlay];
		g_loadingOverlay = overlay;
	});
}

void OpenQ4_Apple_DismissStartupLoadingOverlay(void) {
	OpenQ4_OnMainRunLoop(^{
		if (g_loadingOverlay == nil) {
			return;
		}
		UIView *overlay = g_loadingOverlay;
		g_loadingOverlay = nil;
		[UIView animateWithDuration:0.2
						 animations:^{ overlay.alpha = 0.0; }
						 completion:^(BOOL finished) {
							 (void)finished;
							 [overlay removeFromSuperview];
						 }];
	});
}

void OpenQ4_Apple_OnLoadingContinueActive(bool active) {
	// The gate opening shows the loaded level; its closing needs nothing.
	if (active) {
		OpenQ4_Apple_DismissStartupLoadingOverlay();
	}
}
