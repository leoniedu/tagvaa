import SwiftUI
import TagvaaCore

/// One outing: header, map, charts and FIT export.
struct OutingView: View {
    @EnvironmentObject var model: AppModel
    let listed: ListedOuting
    @State private var analysis: OutingAnalysis?
    @State private var fitFile: URL?
    @State private var failure: String?
    @State private var saving = false
    @State private var addingCrew = false
    @State private var workout: HealthWorkout?
    @State private var savingToHealth = false

    private var boat: BoatEntry? { model.boats.first { $0.tag == listed.tag } }
    /// The outing as the list has it now, so ticks show as soon as they are written.
    private var current: ListedOuting { model.outings.first { $0.outing == listed.outing } ?? listed }

    /// Who was aboard, by name; ids no longer in the team last.
    private var crewRows: [(user: String, name: String)] {
        let unknown = model.memberNames.isEmpty ? "Membro" : "Ex-membro"
        return current.crew.map { (user: $0, name: model.memberNames[$0] ?? unknown) }
            .sorted { a, b in
                let (ka, kb) = (model.memberNames[a.user] == nil, model.memberNames[b.user] == nil)
                return ka != kb ? !ka : a.name.localizedCaseInsensitiveCompare(b.name) == .orderedAscending
            }
    }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                if let a = analysis {
                    header(a)
                    crewSection
                    TrackMap(analysis: a).frame(height: 320).clipShape(RoundedRectangle(cornerRadius: 12))
                    OutingCharts(analysis: a, rateValidated: boat?.boatClass == .OC6)
                    healthButton
                    if let fitFile {
                        ShareLink(item: fitFile) { Label("Exportar FIT", systemImage: "square.and.arrow.up") }
                            .buttonStyle(.borderedProminent)
                    }
                } else if let failure {
                    Text(failure).foregroundStyle(.secondary)
                } else {
                    ProgressView("Abrindo a saída…").frame(maxWidth: .infinity)
                }
            }
            .padding()
        }
        .navigationTitle(model.boatName(listed.tag))
        .navigationBarTitleDisplayMode(.inline)
        .task { await load() }
        .onDisappear { if let fitFile { try? FileManager.default.removeItem(at: fitFile) } }
    }

    private func header(_ a: OutingAnalysis) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(model.boatName(listed.tag) + (boat.map { " · " + $0.boatClass.rawValue } ?? "")).font(.title2.bold())
            Text(Format.date(a.start).formatted(date: .long, time: .omitted))
            Text("\(Format.time(a.start))–\(Format.time(a.end)) · \(Format.duration(a.duration))").foregroundStyle(.secondary)
            HStack(spacing: 16) {
                Text(Format.km(a.distance)).font(.headline)
                if let v = a.averageSpeed { Text("média " + Format.kmh(v)).font(.headline) }
            }
        }
    }

    private var crewSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Quem estava no barco").font(.headline)
            if crewRows.isEmpty { Text("Ninguém marcado ainda.").foregroundStyle(.secondary) }
            ForEach(crewRows, id: \.user) { row in
                HStack {
                    Text(row.name + (row.user == model.me ? " (você)" : ""))
                    Spacer()
                    Button {
                        set(row.user, false)
                    } label: {
                        Image(systemName: "xmark.circle.fill").foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Tirar \(row.name)")
                }
            }
            HStack {
                if let me = model.me {
                    Toggle(isOn: Binding(get: { current.crew.contains(me) }, set: { set(me, $0) })) {
                        Label("Eu estava", systemImage: current.crew.contains(me) ? "checkmark.circle.fill" : "circle")
                    }
                    .toggleStyle(.button)
                }
                Button { addingCrew = true } label: { Label("Adicionar", systemImage: "person.badge.plus") }
                    .buttonStyle(.bordered)
            }
            .padding(.top, 4)
        }
        .disabled(saving)
        .sheet(isPresented: $addingCrew) { CrewPicker(outing: listed.outing).environmentObject(model) }
    }

    private func set(_ user: String, _ aboard: Bool) {
        saving = true
        Task {
            await model.setAboard(listed.outing, user: user, aboard)
            saving = false
        }
    }

    /// Shown to someone in the crew, on a phone with Health.
    @ViewBuilder private var healthButton: some View {
        if HealthWriter.isAvailable, let me = model.me, current.crew.contains(me), let workout {
            if model.healthSaved.contains(listed.outing) {
                Label("Salvo no Saúde", systemImage: "checkmark.circle").foregroundStyle(.secondary)
            } else {
                Button {
                    savingToHealth = true
                    Task {
                        await model.saveToHealth(workout, outing: listed.outing)
                        savingToHealth = false
                    }
                } label: {
                    Label("Salvar no Saúde", systemImage: "heart")
                }
                .buttonStyle(.bordered)
                .disabled(savingToHealth)
            }
        }
    }

    private func load() async {
        do {
            let (decoded, a) = try await model.openOuting(listed.outing)
            analysis = a
            workout = healthWorkout(decoded, a)
            let folder = FileManager.default.temporaryDirectory.appendingPathComponent("fit", isDirectory: true)
            try? FileManager.default.removeItem(at: folder)
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            let url = folder.appendingPathComponent(fitFileName(boat: model.boatName(listed.tag), start: a.start, timeZone: .current))
            try FitWriter.activity(decoded, a).write(to: url, options: [.atomic, .completeFileProtection])
            fitFile = url
        } catch {
            failure = analysis == nil ? "Não deu para abrir esta saída agora. Tente com internet." : nil
        }
    }
}
