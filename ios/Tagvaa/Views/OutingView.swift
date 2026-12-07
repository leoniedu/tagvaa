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
    @State private var workout: HealthWorkout?
    @State private var savingToHealth = false

    private var boat: BoatEntry? { model.boats.first { $0.tag == listed.tag } }
    /// The outing as the list has it now, so ticks show as soon as they are written.
    private var current: ListedOuting { model.outings.first { $0.outing == listed.outing } ?? listed }

    /// The team's members by name, then ids aboard who are no longer in the team.
    private var crewRows: [(user: String, name: String, aboard: Bool)] {
        let crew = Set(current.crew)
        let members = model.memberNames.sorted { $0.value.localizedCompare($1.value) == .orderedAscending }
            .map { (user: $0.key, name: $0.value, aboard: crew.contains($0.key)) }
        let former = current.crew.filter { model.memberNames[$0] == nil }
            .map { (user: $0, name: model.memberNames.isEmpty ? "Membro" : "Ex-membro", aboard: true) }
        return members + former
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
            ForEach(crewRows, id: \.user) { row in
                Button {
                    saving = true
                    Task {
                        await model.setAboard(listed.outing, user: row.user, !row.aboard)
                        saving = false
                    }
                } label: {
                    HStack {
                        Image(systemName: row.aboard ? "checkmark.circle.fill" : "circle")
                            .foregroundStyle(row.aboard ? Color.accentColor : .secondary)
                        Text(row.name + (row.user == model.me ? " (você)" : ""))
                        Spacer()
                    }
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(saving)
            }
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
