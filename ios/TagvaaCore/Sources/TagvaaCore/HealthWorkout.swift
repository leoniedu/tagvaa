import Foundation

public struct RoutePoint: Equatable, Sendable {
    public var lat: Double
    public var lon: Double
    public var time: Date

    public init(lat: Double, lon: Double, time: Date) {
        self.lat = lat
        self.lon = lon
        self.time = time
    }
}

/// What goes into Apple Health for an outing.
public struct HealthWorkout: Equatable, Sendable {
    public var start: Date
    public var end: Date
    public var meters: Double
    public var route: [RoutePoint]
}

/// The outing's span and distance from its analysis; the route is every fix while not in transport, in time order.
public func healthWorkout(_ d: DecodedOuting, _ a: OutingAnalysis) -> HealthWorkout {
    let date = { (utc: UInt32) in Date(timeIntervalSince1970: TimeInterval(utc)) }
    let route = d.seconds.filter { $0.fix && !$0.transport }.sorted { $0.utc < $1.utc }
        .map { RoutePoint(lat: $0.lat, lon: $0.lon, time: date($0.utc)) }
    return HealthWorkout(start: date(a.start), end: date(a.end), meters: a.distance, route: route)
}
