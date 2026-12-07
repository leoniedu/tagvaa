import SwiftUI
import TagvaaCore

enum Format {
    static func km(_ metres: Double) -> String { String(format: "%.2f km", metres / 1000) }

    static func kmh(_ ms: Double) -> String { String(format: "%.1f km/h", ms * 3.6) }

    static func duration(_ seconds: Int) -> String {
        let h = seconds / 3600, m = (seconds % 3600) / 60
        return h > 0 ? String(format: "%d h %02d min", h, m) : "\(m) min"
    }

    static func date(_ utc: UInt32) -> Date { Date(timeIntervalSince1970: TimeInterval(utc)) }

    static func time(_ utc: UInt32) -> String { date(utc).formatted(date: .omitted, time: .shortened) }
}

struct DaySection: Identifiable {
    var id: DateComponents
    var items: [ListedOuting]
}

/// The Saídas tab: the team's outings by day, newest first.
struct OutingsView: View {
    @EnvironmentObject var model: AppModel

    private var days: [DaySection] {
        groupByDay(model.outings, timeZone: .current).map { DaySection(id: $0.day, items: $0.items) }
    }

    var body: some View {
        NavigationStack {
            List {
                if let line = model.bluetoothLine {
                    Section { Label(line, systemImage: "antenna.radiowaves.left.and.right.slash").foregroundStyle(.orange) }
                }
                if let line = model.syncLine {
                    Section { Label(line, systemImage: "arrow.triangle.2.circlepath") }
                }
                if model.outings.isEmpty {
                    Text("Nenhuma saída ainda. Com o app aberto perto do barco, as saídas gravadas pelo Tag são copiadas.")
                        .foregroundStyle(.secondary)
                }
                ForEach(days) { day in
                    Section(dayTitle(day.id)) {
                        ForEach(day.items, id: \.outing) { o in
                            NavigationLink(value: o.outing) { row(o) }
                        }
                    }
                }
            }
            .navigationTitle("Saídas")
            .navigationDestination(for: String.self) { outing in
                if let o = model.outings.first(where: { $0.outing == outing }) { OutingView(listed: o) }
            }
            .refreshable { await model.refreshOutings() }
        }
    }

    private func dayTitle(_ day: DateComponents) -> String {
        Calendar.current.date(from: day)?.formatted(date: .complete, time: .omitted) ?? ""
    }

    private func row(_ o: ListedOuting) -> some View {
        HStack {
            VStack(alignment: .leading) {
                Text(model.boatName(o.tag)).font(.headline)
                let crew = model.crewLine(o.crew)
                if !crew.isEmpty { Text(crew).font(.subheadline).lineLimit(1) }
                if let s = o.summary { Text(Format.time(s.start)).foregroundStyle(.secondary) }
            }
            Spacer()
            if let s = o.summary {
                VStack(alignment: .trailing) {
                    Text(Format.km(Double(s.distance)))
                    Text(Format.duration(Int(s.end) - Int(s.start))).foregroundStyle(.secondary)
                }
            }
        }
    }
}
