import Charts
import SwiftUI
import TagvaaCore

/// Speed and stroke rate against time of day from the 15 s bins; lines break where a bin has no value.
struct OutingCharts: View {
    let analysis: OutingAnalysis
    /// Stroke rate is validated on OC6 only (parent spec).
    let rateValidated: Bool

    struct Point: Identifiable {
        var time: Date
        var value: Double
        var run: Int
        var id: Date { time }
    }

    private func points(_ value: (Bin) -> Double?) -> [Point] {
        var run = 0
        var out: [Point] = []
        for b in analysis.bins {
            if let v = value(b) {
                out.append(Point(time: Format.date(b.start), value: v, run: run))
            } else {
                run += 1
            }
        }
        return out
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Velocidade (km/h)").font(.headline)
            chart(points { $0.speed.map { $0 * 3.6 } }, unit: "km/h")
            HStack {
                Text("Ritmo (remadas/min)").font(.headline)
                if !rateValidated { Text("não validado").font(.caption).foregroundStyle(.orange) }
            }
            chart(points { $0.rate }, unit: "rpm")
        }
    }

    private func chart(_ data: [Point], unit: String) -> some View {
        Chart(data) { p in
            LineMark(x: .value("Hora", p.time), y: .value(unit, p.value), series: .value("trecho", p.run))
                .interpolationMethod(.monotone)
        }
        .chartXAxis { AxisMarks(values: .automatic(desiredCount: 4)) { _ in AxisGridLine(); AxisValueLabel(format: .dateTime.hour().minute()) } }
        .frame(height: 160)
    }
}
