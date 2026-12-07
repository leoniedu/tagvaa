import CoreLocation
import HealthKit
import TagvaaCore

enum HealthError: Error { case notSaved }

/// Writes one outing to Apple Health as a paddling workout, in the order `saveWorkout` sets; a new writer per save.
/// Distance and route go in only where the paddler allowed them.
final class HealthWriter: WorkoutSink {
    private static let healthStore = HKHealthStore()
    private let store = HealthWriter.healthStore
    private let distanceType = HKQuantityType(.distancePaddleSports)
    private var builder: HKWorkoutBuilder?
    private var workout: HKWorkout?

    /// False on the Mac and on devices without Health.
    static var isAvailable: Bool { HKHealthStore.isHealthDataAvailable() }

    /// Asks for write permission the first time, then saves.
    static func save(_ w: HealthWorkout, outing: String) async throws -> HealthSaveResult {
        let types: Set<HKSampleType> = [HKObjectType.workoutType(), HKSeriesType.workoutRoute(), HKQuantityType(.distancePaddleSports)]
        try await healthStore.requestAuthorization(toShare: types, read: [])
        return try await saveWorkout(w, outing: outing, to: HealthWriter())
    }

    private func allowed(_ type: HKObjectType) -> Bool { store.authorizationStatus(for: type) == .sharingAuthorized }

    func begin(at start: Date) async throws {
        guard allowed(HKObjectType.workoutType()) else { throw HKError(.errorAuthorizationDenied) }
        let config = HKWorkoutConfiguration()
        config.activityType = .paddleSports
        config.locationType = .outdoor
        let b = HKWorkoutBuilder(healthStore: store, configuration: config, device: nil)
        builder = b
        try await b.beginCollection(at: start)
    }

    private func metadata(_ sync: HealthSync) -> [String: Any] {
        [HKMetadataKeySyncIdentifier: sync.id, HKMetadataKeySyncVersion: sync.version]
    }

    func addDistance(_ meters: Double, start: Date, end: Date, sync: HealthSync) async throws {
        guard let builder, allowed(distanceType) else { return }
        let sample = HKQuantitySample(type: distanceType, quantity: HKQuantity(unit: .meter(), doubleValue: meters),
                                      start: start, end: end, metadata: metadata(sync))
        try await builder.addSamples([sample])
    }

    func addIdentity(externalID: String, sync: HealthSync) async throws {
        try await builder?.addMetadata(metadata(sync).merging([HKMetadataKeyExternalUUID: externalID, HKMetadataKeyIndoorWorkout: false]) { a, _ in a })
    }

    func finish(at end: Date) async throws {
        guard let builder else { throw HealthError.notSaved }
        try await builder.endCollection(at: end)
        guard let w = try await builder.finishWorkout() else { throw HealthError.notSaved }
        workout = w
    }

    func discard() { builder?.discardWorkout() }

    func addRoute(_ route: [RoutePoint], sync: HealthSync) async throws {
        guard let workout, allowed(HKSeriesType.workoutRoute()) else { throw HKError(.errorAuthorizationDenied) }
        let routeBuilder = HKWorkoutRouteBuilder(healthStore: store, device: nil)
        let locations = route.map {
            CLLocation(coordinate: CLLocationCoordinate2D(latitude: $0.lat, longitude: $0.lon), altitude: 0,
                       horizontalAccuracy: 5, verticalAccuracy: -1, timestamp: $0.time)
        }
        for start in stride(from: 0, to: locations.count, by: 500) {
            try await routeBuilder.insertRouteData(Array(locations[start..<min(start + 500, locations.count)]))
        }
        _ = try await routeBuilder.finishRoute(with: workout, metadata: metadata(sync))
    }
}
