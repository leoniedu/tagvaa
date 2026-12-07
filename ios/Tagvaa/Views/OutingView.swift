import SwiftUI
import TagvaaCore

/// One outing: header, map, charts and FIT export.
struct OutingView: View {
    @EnvironmentObject var model: AppModel
    let listed: ListedOuting
    @State private var analysis: OutingAnalysis?
    @State private var fitFile: URL?
    @State private var failure: String?

    private var boat: BoatEntry? { model.boats.first { $0.tag == listed.tag } }

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                if let a = analysis {
                    header(a)
                    TrackMap(analysis: a).frame(height: 320).clipShape(RoundedRectangle(cornerRadius: 12))
                    OutingCharts(analysis: a, rateValidated: boat?.boatClass == .OC6)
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

    private func load() async {
        do {
            let (decoded, a) = try await model.openOuting(listed.outing)
            analysis = a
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
