import SwiftUI
import TagvaaCore

/// Adds people to an outing's crew: a search over the team's members, who paddles most often first.
struct CrewPicker: View {
    @EnvironmentObject var model: AppModel
    @Environment(\.dismiss) private var dismiss
    let outing: String
    @State private var query = ""
    @State private var adding: String?

    private var aboard: Set<String> { Set(model.outings.first { $0.outing == outing }?.crew ?? []) }

    private var suggestions: [String] {
        let all = crewSuggestions(query, members: model.memberNames, aboard: aboard, recentCrews: model.outings.map(\.crew))
        return query.isEmpty ? Array(all.prefix(30)) : all
    }

    var body: some View {
        NavigationStack {
            List {
                if model.memberNames.isEmpty {
                    Text("Os nomes da equipe ainda não chegaram. Tente com internet.").foregroundStyle(.secondary)
                } else if suggestions.isEmpty {
                    Text(query.isEmpty ? "Todos da equipe já estão no barco." : "Ninguém da equipe com esse nome.")
                        .foregroundStyle(.secondary)
                }
                ForEach(suggestions, id: \.self) { user in
                    Button {
                        adding = user
                        Task {
                            await model.setAboard(outing, user: user, true)
                            adding = nil
                            query = ""
                        }
                    } label: {
                        HStack {
                            Text((model.memberNames[user] ?? "") + (user == model.me ? " (você)" : ""))
                            Spacer()
                            if adding == user { ProgressView() } else { Image(systemName: "plus.circle") }
                        }
                    }
                    .disabled(adding != nil)
                }
            }
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always), prompt: "Nome")
            .autocorrectionDisabled()
            .navigationTitle("Quem estava no barco")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button("Pronto") { dismiss() } } }
        }
    }
}
