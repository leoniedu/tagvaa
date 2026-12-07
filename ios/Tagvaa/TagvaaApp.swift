import SwiftUI

@main
struct TagvaaApp: App {
    @StateObject private var model = AppModel.shared
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            RootView()
                .environmentObject(model)
                .onOpenURL { url in Task { await model.open(url) } }
                .onContinueUserActivity(NSUserActivityTypeBrowsingWeb) { activity in
                    if let url = activity.webpageURL { Task { await model.open(url) } }
                }
        }
        .onChange(of: phase, initial: true) { _, now in
            switch now {
            case .active: Task { await model.becameActive() }
            case .background: model.resignedActive()
            default: break
            }
        }
    }
}
