// Copyright (C) 2026 DarkMatter Productions. GPL-3.0-or-later.
//
// SwiftUI @main App entry point for visionOS.
// Hosts SDL3's UIKit window inside a WindowGroup and declares the mixed
// ImmersiveSpace for the world-locked stereoscopic 3D panel.

import AVFAudio
import CompositorServices
import SwiftUI

@_cdecl("OpenQ4_SetSpatialAudioFront")
func OpenQ4_SetSpatialAudioFront(_ front: Bool) {
    let session = AVAudioSession.sharedInstance()
    do {
        if front {
            try session.setIntendedSpatialExperience(
                .headTracked(soundStageSize: .large, anchoringStrategy: .front))
        } else {
            try session.setIntendedSpatialExperience(
                .headTracked(soundStageSize: .automatic, anchoringStrategy: .automatic))
        }
        OpenQ4_Vision3D_NoteSpatialAudio(front ? 1 : 0)
    } catch {
        OpenQ4_Vision3D_NoteSpatialAudio(-1)
    }
}

final class OpenQ4VisionAppModel: ObservableObject {
    static let shared = OpenQ4VisionAppModel()
    @Published var immersive = false
    @Published var engineRunning = false
}

@_cdecl("OpenQ4_SetEngineRunning")
func OpenQ4_SetEngineRunning(_ running: Bool) {
    DispatchQueue.main.async { OpenQ4VisionAppModel.shared.engineRunning = running }
}

@_cdecl("OpenQ4_SetImmersiveMode")
func OpenQ4_SetImmersiveMode(_ on: Bool) {
    DispatchQueue.main.async { OpenQ4VisionAppModel.shared.immersive = on }
}

struct OpenQ4CompositorConfiguration: CompositorLayerConfiguration {
    func makeConfiguration(capabilities: LayerRenderer.Capabilities,
                           configuration: inout LayerRenderer.Configuration) {
        let wantFoveation = true
        let fov = capabilities.supportsFoveation
        let layouts = capabilities.supportedLayouts(options: fov ? [.foveationEnabled] : [])
        configuration.isFoveationEnabled = fov
        configuration.layout = layouts.contains(.dedicated)
            ? .dedicated
            : (layouts.contains(.layered) ? .layered : .dedicated)
        configuration.colorFormat = capabilities.supportedColorFormats.first ?? .bgra8Unorm_srgb
        configuration.depthFormat = capabilities.supportedDepthFormats.first ?? .depth32Float
        OpenQ4_Vision3D_NoteLayoutCaps(
            layouts.contains(.dedicated) ? 1 : 0,
            layouts.contains(.layered) ? 1 : 0,
            layouts.contains(.shared) ? 1 : 0,
            capabilities.supportsFoveation ? 1 : 0,
            wantFoveation ? 1 : 0,
            fov ? 1 : 0)
    }
}

struct OpenQ4WindowView: UIViewControllerRepresentable {
    func makeUIViewController(context: Context) -> OpenQ4HostViewController {
        OpenQ4HostViewController()
    }
    func updateUIViewController(_ vc: OpenQ4HostViewController, context: Context) {}
}

struct OpenQ4RootView: View {
    @ObservedObject private var model = OpenQ4VisionAppModel.shared
    @Environment(\.openImmersiveSpace) private var openImmersiveSpace
    @Environment(\.dismissImmersiveSpace) private var dismissImmersiveSpace

    var body: some View {
        OpenQ4WindowView()
            .ignoresSafeArea()
            .onOpenURL { url in
                OpenQ4_Apple_HandleURL(url.absoluteString)
            }
            .ornament(visibility: model.engineRunning ? .visible : .hidden,
                      attachmentAnchor: .scene(.bottom), contentAlignment: .top) {
                HStack(spacing: 16) {
                    Button(model.immersive ? LocalizedStringKey("vision3d.exit") : LocalizedStringKey("vision3d.enter")) {
                        OpenQ4_Vision3D_Set(model.immersive ? 0 : 1)
                    }
                    Button {
                        OpenQ4_Apple_ShowSettings()
                    } label: {
                        Image(systemName: "gearshape.fill")
                    }
                    .accessibilityLabel(LocalizedStringKey("chrome.settings"))
                }
                .font(.title3)
                .buttonStyle(.borderless)
                .padding(.horizontal, 20)
                .padding(.vertical, 12)
                .glassBackgroundEffect()
                .opacity(0.85)
                .padding(.top, 14)
            }
            .onChange(of: model.immersive) { _, on in
                Task {
                    if on {
                        let result = await openImmersiveSpace(id: "OpenQ43D")
                        if case .opened = result, OpenQ4_Vision3D_IsOn() == 0 {
                            await dismissImmersiveSpace()
                            OpenQ4_SetSpatialAudioFront(false)
                            OpenQ4_Vision3D_Finalize()
                        } else if case .opened = result {
                            OpenQ4_SetSpatialAudioFront(true)
                            OpenQ4_Vision3D_SpaceOpened()
                        } else {
                            OpenQ4_Vision3D_Set(0)
                        }
                    } else {
                        await dismissImmersiveSpace()
                        OpenQ4_SetSpatialAudioFront(false)
                        OpenQ4_Vision3D_Finalize()
                    }
                }
            }
    }
}

@main
struct OpenQ4VisionApp: App {
    var body: some Scene {
        WindowGroup {
            OpenQ4RootView()
        }
        ImmersiveSpace(id: "OpenQ43D") {
            CompositorLayer(configuration: OpenQ4CompositorConfiguration()) { layerRenderer in
                let renderThread = Thread { OpenQ4_Immersive_Run(layerRenderer) }
                renderThread.name = "openQ4-immersive"
                renderThread.stackSize = 2 << 20
                renderThread.start()
            }
        }
        .immersionStyle(selection: .constant(.mixed), in: .mixed)
    }
}
