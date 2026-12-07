import SwiftUI
import TagvaaCore

struct RootView: View {
    @EnvironmentObject var model: AppModel

    var body: some View {
        Group {
            switch model.state {
            case .signedOut:
                SignInView()
            case .noTeam:
                Text("Sem equipe")
            case .pending:
                Text("Esperando um admin aprovar a sua entrada.")
            case .pick(let teams):
                Text("\(teams.count) equipes")
            case .keysMissing:
                Text("As chaves da equipe não estão neste aparelho.")
            case .ready(let c):
                Text(c.name)
            }
        }
        .alert(model.message ?? "", isPresented: Binding(get: { model.message != nil }, set: { if !$0 { model.message = nil } })) {
            Button("OK", role: .cancel) {}
        }
    }
}
