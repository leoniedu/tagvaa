import SwiftUI
import TagvaaCore

struct ClaimTarget: Identifiable {
    var id: UUID
    var tag: String
}

struct BoatEdit: Identifiable {
    var entry: BoatEntry
    var id: String { entry.tag }
}

/// The Equipe tab: boats, Tags nearby to claim, members, requests and the invite link.
struct TeamView: View {
    @EnvironmentObject var model: AppModel
    let context: TeamContext
    @State private var members: [(user: String, name: String, isAdmin: Bool)] = []
    @State private var requests: [(user: String, name: String)] = []
    @State private var invite: URL?
    @State private var confirmNewLink = false
    @State private var editing: BoatEdit?
    @State private var claiming: ClaimTarget?

    var body: some View {
        NavigationStack {
            List {
                Section("Barcos") {
                    if model.teamTags.isEmpty { Text("Nenhum Tag registrado.").foregroundStyle(.secondary) }
                    ForEach(model.teamTags.sorted(), id: \.self) { tag in boatRow(tag) }
                }
                if context.canClaim, !model.unclaimed.isEmpty {
                    Section("Tag novo por perto") {
                        ForEach(model.unclaimed, id: \.0) { id, tag in
                            Button("Tag …\(tag.suffix(4).uppercased())") { claiming = ClaimTarget(id: id, tag: tag) }
                        }
                    }
                }
                if context.isAdmin, !context.canClaim {
                    Section {
                        Text("Para registrar Tags, este aparelho precisa da chave de admin da equipe. Ligue o Porta-chaves do iCloud no aparelho onde a equipe foi criada e neste.")
                            .foregroundStyle(.secondary)
                    }
                }
                Section("Membros") {
                    ForEach(members, id: \.user) { m in
                        HStack {
                            Text(m.name)
                            Spacer()
                            if m.isAdmin { Text("admin").foregroundStyle(.secondary) }
                        }
                    }
                }
                if context.isAdmin {
                    if !requests.isEmpty {
                        Section("Pedidos para entrar") {
                            ForEach(requests, id: \.user) { r in
                                HStack {
                                    Text(r.name)
                                    Spacer()
                                    Button("Recusar") { decide(r.user, false) }
                                    Button("Aprovar") { decide(r.user, true) }.bold()
                                }
                                .buttonStyle(.borderless)
                            }
                        }
                    }
                    Section {
                        if let invite {
                            ShareLink("Convidar", item: invite)
                            Button("Novo link", role: .destructive) { confirmNewLink = true }
                        } else {
                            Button("Criar link de convite") { Task { await loadInvite(renew: false) } }
                        }
                    } footer: {
                        Text("Quem receber o link pede para entrar e você aprova aqui.")
                    }
                }
                Section {
                    NavigationLink("Ajustes") { SettingsView(context: context) }
                }
            }
            .navigationTitle(context.name)
            .task { await load() }
            .refreshable { await load() }
            .confirmationDialog("Criar um link novo? O link atual para de funcionar.", isPresented: $confirmNewLink,
                                titleVisibility: .visible) {
                Button("Criar link novo", role: .destructive) { Task { await loadInvite(renew: true) } }
            }
            .sheet(item: $editing) { BoatEditView(entry: $0.entry) }
            .sheet(item: $claiming) { ClaimView(target: $0, teamName: context.name) }
        }
    }

    @ViewBuilder
    private func boatRow(_ tag: String) -> some View {
        let boat = model.boats.first { $0.tag == tag }
        let seen = model.tagSeen[tag]
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(boat?.boat ?? "Tag …\(tag.suffix(4).uppercased())").font(.headline)
                if let c = boat?.boatClass { Text(c.rawValue).foregroundStyle(.secondary) }
                Spacer()
                if context.isAdmin {
                    Button("Editar") { editing = BoatEdit(entry: boat ?? BoatEntry(tag: tag, boat: "", boatClass: .OC6)) }
                        .buttonStyle(.borderless)
                }
            }
            if let seen {
                if let last = seen.lastSync {
                    Text("Sincronizado \(last.formatted(.relative(presentation: .named)))").font(.caption)
                }
                Text("Memória: \(seen.hello.blocksUsed) de \(seen.hello.blocksTotal) blocos").font(.caption)
                if seen.hello.lostOutings > 0 {
                    Text("\(seen.hello.lostOutings) saídas perdidas (memória cheia)").font(.caption).foregroundStyle(.orange)
                }
                if !seen.keysMatch { Text("Chaves não conferem").font(.caption).foregroundStyle(.red) }
            } else {
                Text("Ainda não sincronizado por este aparelho").font(.caption).foregroundStyle(.secondary)
            }
        }
    }

    private func load() async {
        do {
            let r = try await model.account.members(context)
            members = r.members
            requests = r.requests
        } catch {
            model.show(error)
        }
        if context.isAdmin, invite == nil { invite = try? model.account.storedInvite(context) }
    }

    private func loadInvite(renew: Bool) async {
        do {
            invite = try await model.account.inviteURL(context, renew: renew)
        } catch {
            model.show(error)
        }
    }

    private func decide(_ user: String, _ approve: Bool) {
        Task {
            do {
                try await model.account.decide(context, user: user, approve: approve)
                await load()
            } catch {
                model.show(error)
            }
        }
    }
}

/// An admin renames a boat or changes its class.
struct BoatEditView: View {
    @EnvironmentObject var model: AppModel
    @Environment(\.dismiss) private var dismiss
    @State var entry: BoatEntry
    @State private var working = false

    var body: some View {
        NavigationStack {
            Form {
                TextField("Nome do barco", text: $entry.boat)
                Picker("Classe", selection: $entry.boatClass) {
                    ForEach(BoatClass.allCases, id: \.self) { Text($0.rawValue) }
                }
            }
            .navigationTitle("Barco")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button("Cancelar") { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    Button("Salvar") {
                        working = true
                        Task {
                            do {
                                try await model.setBoat(entry)
                                dismiss()
                            } catch {
                                model.show(error)
                            }
                            working = false
                        }
                    }
                    .disabled(working || entry.boat.isEmpty)
                }
            }
        }
    }
}
