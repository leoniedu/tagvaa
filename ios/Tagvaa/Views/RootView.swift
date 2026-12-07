import SwiftUI
import TagvaaCore

struct RootView: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        Group {
            switch model.state {
            case .signedOut:
                SignInView()
            case .ready(let c):
                TabView {
                    Text("Saídas")
                        .tabItem { Label("Saídas", systemImage: "list.bullet") }
                    TeamView(context: c)
                        .tabItem { Label("Equipe", systemImage: "person.3") }
                }
            default:
                NoTeamView(state: model.state)
            }
        }
        .sheet(isPresented: $model.linkNeedsName) { JoinView() }
        .alert(model.message ?? "", isPresented: Binding(get: { model.message != nil }, set: { if !$0 { model.message = nil } })) {
            Button("OK", role: .cancel) {}
        }
    }
}
