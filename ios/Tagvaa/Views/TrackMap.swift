import MapKit
import SwiftUI
import TagvaaCore

/// The track, each paddling segment coloured by its 15 s speed band; transport in grey; nothing across gaps.
struct TrackMap: View {
    let analysis: OutingAnalysis

    static let bands: [Color] = [.blue, .cyan, .green, .orange, .red]

    private func color(_ kind: Segment.Kind) -> Color {
        switch kind {
        case .paddling(let band): Self.bands[min(max(band, 0), Self.bands.count - 1)]
        case .transport: .gray
        }
    }

    var body: some View {
        Map {
            ForEach(Array(analysis.segments.enumerated()), id: \.offset) { _, segment in
                MapPolyline(coordinates: segment.points.map { CLLocationCoordinate2D(latitude: $0.lat, longitude: $0.lon) })
                    .stroke(color(segment.kind), lineWidth: 4)
            }
        }
        .mapStyle(.standard(elevation: .flat))
        .overlay(alignment: .bottomLeading) { legend.padding(8) }
    }

    private var legend: some View {
        let s = analysis.scale
        let flat = s.high - s.low < 0.1
        return VStack(alignment: .leading, spacing: 2) {
            if flat {
                chip(Self.bands[2], String(format: "%.1f km/h", s.low * 3.6))
            } else {
                ForEach((0..<5).reversed(), id: \.self) { k in
                    let step = (s.high - s.low) / 5
                    chip(Self.bands[k], String(format: "%.1f–%.1f km/h", (s.low + step * Double(k)) * 3.6,
                                               (s.low + step * Double(k + 1)) * 3.6))
                }
            }
            if analysis.segments.contains(where: { $0.kind == .transport }) { chip(.gray, "transporte") }
        }
        .font(.caption2)
        .padding(6)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 8))
    }

    private func chip(_ c: Color, _ label: String) -> some View {
        HStack(spacing: 4) {
            RoundedRectangle(cornerRadius: 2).fill(c).frame(width: 14, height: 4)
            Text(label)
        }
    }
}
