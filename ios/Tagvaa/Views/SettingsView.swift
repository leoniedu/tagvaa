import SwiftUI
import TagvaaCore

/// Sign out, delete the team (admins) and delete the account.
struct SettingsView: View {
    @EnvironmentObject var model: AppModel
    let context: TeamContext?
    @State private var typed = ""
    @State private var confirmAccount = false
    @State private var lastAdmin = false
    @State private var working = false

    var body: some View {
        Form {
            Section {
                Button("Sair") { Task { await model.signOut() } }
            } footer: {
                Text("As chaves da equipe ficam no Porta-chaves; entre de novo para voltar.")
            }
            if let c = context, c.isAdmin {
                Section {
                    TextField("Digite \"\(c.name)\" para confirmar", text: $typed)
                        .autocorrectionDisabled()
                    Button("Apagar equipe", role: .destructive) { run { try await model.deleteTeam() } }
                        .disabled(working || typed != c.name)
                } header: {
                    Text("Apagar equipe")
                } footer: {
                    Text("Apaga a equipe, os Tags registrados nela e todas as saídas no serviço e neste aparelho.")
                }
            }
            Section {
                Button("Apagar conta", role: .destructive) { confirmAccount = true }
                    .disabled(working)
            } footer: {
                Text("Apaga a sua conta no serviço, as chaves das equipes e as saídas guardadas neste aparelho.")
            }
            if let url = model.privacyURL {
                Section { Link("Política de privacidade", destination: url) }
            }
        }
        .navigationTitle("Ajustes")
        .confirmationDialog("Apagar a sua conta?", isPresented: $confirmAccount, titleVisibility: .visible) {
            Button("Apagar conta", role: .destructive) {
                run {
                    do {
                        try await model.deleteAccount()
                    } catch AccountError.lastAdmin {
                        lastAdmin = true
                    }
                }
            }
        }
        .alert("Você é o último admin", isPresented: $lastAdmin) {
            Button("OK", role: .cancel) {}
        } message: {
            Text("A equipe tem outros membros. Apague a equipe antes (acima) e depois a conta.")
        }
    }

    private func run(_ action: @escaping () async throws -> Void) {
        working = true
        Task {
            do {
                try await action()
            } catch {
                model.show(error)
            }
            working = false
        }
    }
}
