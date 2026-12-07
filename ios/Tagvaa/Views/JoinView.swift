import SwiftUI
import TagvaaCore

/// Opening a member link for a team this account is not in: the name the team will see.
struct JoinView: View {
    @EnvironmentObject var model: AppModel
    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var working = false

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Text("Você recebeu um convite para uma equipe. Um admin vai aprovar a sua entrada.")
                    TextField("Seu nome", text: $name)
                }
                Section {
                    Button("Pedir para entrar") {
                        working = true
                        Task {
                            do {
                                try await model.join(memberName: name)
                                dismiss()
                            } catch {
                                model.show(error)
                            }
                            working = false
                        }
                    }
                    .disabled(working || name.isEmpty || name.count > Account.nameMax)
                }
            }
            .navigationTitle("Entrar na equipe")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancelar") {
                        model.pendingLink = nil
                        model.linkNeedsName = false
                    }
                }
            }
        }
    }
}
