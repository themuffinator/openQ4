// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//
// App Intents & Shortcuts for iOS, iPadOS, and visionOS.
// All intents route exclusively through OpenQ4_Apple_HandleURL() so URL links
// and Siri/Shortcuts share one validated allowlist and engine startup queue.

import AppIntents
import Foundation

@available(iOS 16.0, visionOS 1.0, *)
struct OpenQ4PlayIntent: AppIntent {
    static var title: LocalizedStringResource = "Play Quake 4"
    static var description = IntentDescription("Opens openQ4.")
    static var openAppWhenRun: Bool = true

    @MainActor
    func perform() async throws -> some IntentResult {
        OpenQ4_Apple_HandleURL("openq4://")
        return .result()
    }
}

@available(iOS 16.0, visionOS 1.0, *)
struct OpenQ4ContinueIntent: AppIntent {
    static var title: LocalizedStringResource = "Continue"
    static var description = IntentDescription("Loads your newest savegame, or opens openQ4 if none exists.")
    static var openAppWhenRun: Bool = true

    @MainActor
    func perform() async throws -> some IntentResult {
        OpenQ4_Apple_HandleURL("openq4://continue")
        return .result()
    }
}

@available(iOS 16.0, visionOS 1.0, *)
struct OpenQ4LoadMapIntent: AppIntent {
    static var title: LocalizedStringResource = "Load Map"
    static var description = IntentDescription("Loads a map by name, such as game/airdefense1 or mp/q4dm1.")
    static var openAppWhenRun: Bool = true

    @Parameter(title: "Map", requestValueDialog: "Which map?")
    var map: String

    @MainActor
    func perform() async throws -> some IntentResult {
        let trimmed = map.trimmingCharacters(in: .whitespacesAndNewlines)
        let encoded = trimmed.addingPercentEncoding(withAllowedCharacters: .urlPathAllowed) ?? ""
        OpenQ4_Apple_HandleURL("openq4://map/\(encoded)")
        return .result()
    }
}

@available(iOS 16.0, visionOS 1.0, *)
struct OpenQ4Shortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(
            intent: OpenQ4PlayIntent(),
            phrases: [
                "Play Quake 4 in \(.applicationName)",
                "Play \(.applicationName)"
            ],
            shortTitle: "Play Quake 4",
            systemImageName: "gamecontroller.fill"
        )
        AppShortcut(
            intent: OpenQ4ContinueIntent(),
            phrases: [
                "Continue in \(.applicationName)",
                "Continue my game in \(.applicationName)"
            ],
            shortTitle: "Continue",
            systemImageName: "play.fill"
        )
        AppShortcut(
            intent: OpenQ4LoadMapIntent(),
            phrases: [
                "Load a map in \(.applicationName)"
            ],
            shortTitle: "Load Map",
            systemImageName: "map.fill"
        )
    }
}
