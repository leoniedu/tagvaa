import SwiftUI
import TagvaaCore
import UIKit

/// An admin registers a blank Tag in range for the team (spec "Claim").
struct ClaimView: View {
    @EnvironmentObject var model: AppModel
    @Environment(\.dismiss) private var dismiss
    let target: ClaimTarget
    let teamName: String
    @State private var boat = ""
    @State private var boatClass = BoatClass.OC6
    @State private var told = false
    @State private var working = false
    @State private var failure: String?

    private var sticker: String {
        "Este barco tem um Tag tagvaa. Ele grava a posição, a velocidade e o ritmo das remadas de cada saída, "
            + "e a equipe \(teamName) vê esses dados no app tagvaa."
    }

    var body: some View {
        NavigationStack {
            Form {
                Section("Barco") {
                    TextField("Nome do barco", text: $boat)
                    Picker("Classe", selection: $boatClass) {
                        ForEach(BoatClass.allCases, id: \.self) { Text($0.rawValue) }
                    }
                }
                Section {
                    Text(sticker)
                    Button("Copiar") { UIPasteboard.general.string = sticker }
                    ShareLink("Compartilhar", item: sticker)
                } header: {
                    Text("Adesivo")
                } footer: {
                    Text("Cole no barco, onde quem rema vê.")
                }
                Section {
                    Toggle("Quem rema neste barco vai saber que ele grava", isOn: $told)
                }
                Section {
                    Button("Registrar o Tag …\(target.tag.suffix(4).uppercased())") { claim() }
                        .disabled(working || boat.isEmpty || boat.count > Account.nameMax || !told)
                    if working { ProgressView("Gravando as chaves no Tag (até 40 s)…") }
                }
                if let failure {
                    Section { Text(failure).foregroundStyle(.red) }
                }
            }
            .navigationTitle("Tag novo")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancelar") { dismiss() }.disabled(working) }
            }
        }
    }

    private func claim() {
        working = true
        failure = nil
        Task {
            do {
                try await model.claim(target.id, boat: boat, boatClass: boatClass)
                dismiss()
            } catch ClaimError.alreadyClaimed {
                failure = "Este Tag já é de uma equipe. Para trazer para esta, reinicie o Tag pelo cabo."
            } catch ClaimError.keysDidNotTake {
                failure = "O Tag não aceitou as chaves. Reinicie o Tag pelo cabo e registre de novo."
            } catch ClaimError.noAdminKey {
                failure = "Este aparelho não tem a chave de admin da equipe."
            } catch {
                failure = "Não deu certo (\(error.localizedDescription)). Chegue perto do Tag e tente de novo."
            }
            working = false
        }
    }
}
