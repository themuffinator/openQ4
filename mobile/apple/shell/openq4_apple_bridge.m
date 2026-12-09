// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
/*
 * Thread-safe engine command queue and optional DEBUG-only localhost console
 * bridge for iOS, iPadOS, and visionOS.
 *
 * Public / Release builds compile out the socket listener completely so no
 * listening port or external console entry point exists in shipped binaries.
 */
#import <Foundation/Foundation.h>
#include "openq4_apple_blackbox.h"
#include "openq4_apple_bridge.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#if defined(DEBUG) && !defined(OPENQ4_PUBLIC_BUILD)
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include "openq4_apple_mvkenv.h"
#include "openq4_apple_url.h"
#endif

// Implemented on the engine side in src/sys/macos/macos_sdl3_main.cpp.
extern void OpenQ4_Apple_ExecuteConsoleCommand(const char *cmd);

#define OPENQ4_BRIDGE_MAX_QUEUE 64
#define OPENQ4_BRIDGE_MAX_CMD 1024
#define OPENQ4_BRIDGE_DEFAULT_PORT 8774

static pthread_mutex_t g_queueLock = PTHREAD_MUTEX_INITIALIZER;
static char *g_queue[OPENQ4_BRIDGE_MAX_QUEUE];
static int g_queueCount = 0;

void OpenQ4_Apple_QueueConsoleCommand(const char *cmd) {
	if (cmd == NULL || cmd[0] == '\0') {
		return;
	}
	pthread_mutex_lock(&g_queueLock);
	if (g_queueCount < OPENQ4_BRIDGE_MAX_QUEUE) {
		g_queue[g_queueCount++] = strdup(cmd);
	}
	pthread_mutex_unlock(&g_queueLock);
}

void OpenQ4_Apple_DrainConsoleCommands(void) {
	char *batch[OPENQ4_BRIDGE_MAX_QUEUE];
	int count = 0;

	pthread_mutex_lock(&g_queueLock);
	for (int i = 0; i < g_queueCount; ++i) {
		batch[count++] = g_queue[i];
	}
	g_queueCount = 0;
	pthread_mutex_unlock(&g_queueLock);

	for (int i = 0; i < count; ++i) {
		if (batch[i] != NULL) {
			OpenQ4_Apple_ExecuteConsoleCommand(batch[i]);
			free(batch[i]);
		}
	}
}

#if defined(DEBUG) && !defined(OPENQ4_PUBLIC_BUILD)

static volatile int g_bridgeStarted = 0;

bool OpenQ4_Apple_BridgeEnabled(void) {
	const char *env = getenv("OPENQ4_CONSOLE_BRIDGE");
	return env != NULL && strcmp(env, "1") == 0;
}

static int HandleLocalBridgeCommand(int clientFd, const char *line) {
	if (line[0] != '!') {
		return 0;
	}
	if (strcmp(line, "!ping") == 0) {
		const char *reply = "pong\n";
		(void)send(clientFd, reply, strlen(reply), 0);
		return 1;
	}
	if (strcmp(line, "!mvkenv") == 0) {
		char reply[2100];
		snprintf(reply, sizeof(reply), "mvk.env: %s\n", OpenQ4_Apple_MvkEnvApplied());
		(void)send(clientFd, reply, strlen(reply), 0);
		return 1;
	}
	if (strcmp(line, "!urlinfo") == 0) {
		OpenQ4_Apple_ReportURLHandler();
		return 1;
	}
	return 1;
}

static void *BridgeListenThread(void *unused) {
	(void)unused;
	pthread_setname_np("openQ4-dev-bridge");

	int port = OPENQ4_BRIDGE_DEFAULT_PORT;
	const char *portEnv = getenv("OPENQ4_BRIDGE_PORT");
	if (portEnv != NULL && portEnv[0] != '\0') {
		const long parsed = strtol(portEnv, NULL, 10);
		if (parsed > 0 && parsed < 65536) {
			port = (int)parsed;
		}
	}

	const int listenFd = socket(AF_INET, SOCK_STREAM, 0);
	if (listenFd < 0) {
		return NULL;
	}
	int yes = 1;
	(void)setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	// Bind loopback only so debug bridges are never exposed to the local network.
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons((uint16_t)port);

	if (bind(listenFd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
		listen(listenFd, 1) != 0) {
		close(listenFd);
		return NULL;
	}
	OpenQ4_Apple_BlackBoxLog("bridge: listening on 127.0.0.1:%d", port);

	for (;;) {
		const int fd = accept(listenFd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		char line[OPENQ4_BRIDGE_MAX_CMD];
		int used = 0;
		for (;;) {
			char ch = '\0';
			const ssize_t n = recv(fd, &ch, 1, 0);
			if (n <= 0) {
				break;
			}
			if (ch == '\n' || ch == '\r') {
				if (used > 0) {
					line[used] = '\0';
					if (!HandleLocalBridgeCommand(fd, line)) {
						OpenQ4_Apple_QueueConsoleCommand(line);
					}
					used = 0;
				}
				continue;
			}
			if (used < (int)sizeof(line) - 1) {
				line[used++] = ch;
			}
		}
		close(fd);
	}
	close(listenFd);
	return NULL;
}

void OpenQ4_Apple_BridgeStart(void) {
	if (g_bridgeStarted || !OpenQ4_Apple_BridgeEnabled()) {
		return;
	}
	g_bridgeStarted = 1;
	pthread_t tid;
	if (pthread_create(&tid, NULL, BridgeListenThread, NULL) == 0) {
		pthread_detach(tid);
	}
}

#else

bool OpenQ4_Apple_BridgeEnabled(void) {
	return false;
}

void OpenQ4_Apple_BridgeStart(void) {
}

#endif
