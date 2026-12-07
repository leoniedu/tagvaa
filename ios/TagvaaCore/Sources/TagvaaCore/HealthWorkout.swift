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

/// The outing's span without the transport at either end, its distance from the analysis, and the route: every
/// fix while not in transport, in time order. An outing that is all transport keeps the analysis span.
public func healthWorkout(_ d: DecodedOuting, _ a: OutingAnalysis) -> HealthWorkout {
    let date = { (utc: UInt32) in Date(timeIntervalSince1970: TimeInterval(utc)) }
    let seconds = d.seconds.sorted { $0.utc < $1.utc }
    let afloat = seconds.filter { !$0.transport }
    var (start, end) = (a.start, a.end)
    if let first = afloat.first, let last = afloat.last {
        if seconds.first?.transport == true { start = first.utc }
        if seconds.last?.transport == true { end = last.utc }
    }
    let route = afloat.filter(\.fix).map { RoutePoint(lat: $0.lat, lon: $0.lon, time: date($0.utc)) }
    return HealthWorkout(start: date(start), end: date(end), meters: a.distance, route: route)
}

/// Where a workout is written: HealthKit in the app, a fake in tests.
public protocol WorkoutSink: AnyObject {
    func begin(at start: Date) async throws
    func addDistance(_ meters: Double, start: Date, end: Date, sync: HealthSync) async throws
    func addIdentity(externalID: String, sync: HealthSync) async throws
    func finish(at end: Date) async throws
    func discard()
    func addRoute(_ route: [RoutePoint], sync: HealthSync) async throws
}

/// Health's sync identifier and version for one saved object.
public struct HealthSync: Equatable, Sendable {
    public var id: String
    public var version: Int
}

public enum HealthSaveResult: Equatable, Sendable { case saved, savedWithoutRoute }

/// Saves the workout with `tagvaa-<outing>` as its external id. Once finished it is saved: a route that fails
/// to go in loses only the route. A failure before then discards what was begun. The workout, its distance and
/// its route carry sync identifiers from the outing, versioned by the save time in milliseconds, so Health
/// replaces an earlier save of the same outing (after a reinstall, say) instead of keeping both.
public func saveWorkout(_ w: HealthWorkout, outing: String, savedAt: Date = Date(), to sink: WorkoutSink) async throws -> HealthSaveResult {
    let version = Int(savedAt.timeIntervalSince1970 * 1000)
    let sync = { (suffix: String) in HealthSync(id: "tagvaa-" + outing + suffix, version: version) }
    do {
        try await sink.begin(at: w.start)
        if w.meters > 0 { try await sink.addDistance(w.meters, start: w.start, end: w.end, sync: sync("-distance")) }
        try await sink.addIdentity(externalID: "tagvaa-" + outing, sync: sync(""))
        try await sink.finish(at: w.end)
    } catch {
        sink.discard()
        throw error
    }
    guard !w.route.isEmpty else { return .saved }
    do {
        try await sink.addRoute(w.route, sync: sync("-route"))
    } catch {
        return .savedWithoutRoute
    }
    return .saved
}
