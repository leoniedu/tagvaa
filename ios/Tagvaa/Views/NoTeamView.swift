import SwiftUI
import TagvaaCore

/// Signed in without a usable team: create one, open an invite link, wait for approval, or pick.
struct NoTeamView: View {
    @EnvironmentObject var model: AppModel
    let state: TeamState
    @State private var teamName = ""
    @State private var yourName = ""
    @State private var link = ""
    @State private var working = false

    var body: some View {
        NavigationStack {
            Form {
                switch state {
                case .pending:
                    Section {
                        Text("Pedido enviado. Um admin da equipe precisa aprovar a sua entrada.")
                        Button("Atualizar") { Task { await model.becameActive() } }
                    }
                case .keysMissing:
                    Section {
                        Text("Você está numa equipe, mas as chaves dela não estão neste aparelho: o Porta-chaves do iCloud pode estar desligado ou ainda sincronizando. Abra de novo o link da equipe, atual ou antigo.")
                    }
                case .pick(let teams):
                    Section("Qual equipe usar neste aparelho?") {
                        ForEach(teams, id: \.self) { team in
                            Button("Equipe \(team.prefix(6))") { Task { await model.pick(team) } }
                        }
                    }
                default:
                    Section("Criar equipe") {
                        TextField("Nome da equipe", text: $teamName)
                        TextField("Seu nome", text: $yourName)
                        Button("Criar equipe") { create() }
                            .disabled(working || teamName.isEmpty || yourName.isEmpty
                                      || teamName.count > Account.nameMax || yourName.count > Account.nameMax)
                    }
                }
                if case .pick = state {} else {
                    Section("Entrar numa equipe") {
                        TextField("Cole o link de convite que você recebeu", text: $link)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                        Button("Abrir link") {
                            guard let url = URL(string: link.trimmingCharacters(in: .whitespacesAndNewlines)) else { return }
                            Task { await model.open(url) }
                        }
                        .disabled(link.isEmpty)
                    }
                }
                Section {
                    NavigationLink("Ajustes") { SettingsView(context: nil) }
                }
            }
            .navigationTitle("tagvaa")
        }
    }

    private func create() {
        working = true
        Task {
            do {
                try await model.createTeam(name: teamName, memberName: yourName)
            } catch {
                model.show(error)
            }
            working = false
        }
    }
}
