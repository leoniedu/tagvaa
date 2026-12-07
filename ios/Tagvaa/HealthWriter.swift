import CoreLocation
import HealthKit
import TagvaaCore

enum HealthError: Error { case notSaved }

/// Saves an outing to Apple Health as a paddling workout with its route, when the paddler taps for it.
final class HealthWriter {
    static let shared = HealthWriter()
    private let store = HKHealthStore()

    /// False on the Mac and on devices without Health.
    static var isAvailable: Bool { HKHealthStore.isHealthDataAvailable() }

    private var shareTypes: Set<HKSampleType> {
        [HKObjectType.workoutType(), HKSeriesType.workoutRoute(), HKQuantityType(.distancePaddleSports)]
    }

    /// Asks for write permission the first time; the workout carries `tagvaa-<outing>` as its external id.
    func save(_ w: HealthWorkout, outing: String) async throws {
        try await store.requestAuthorization(toShare: shareTypes, read: [])
        let config = HKWorkoutConfiguration()
        config.activityType = .paddleSports
        config.locationType = .outdoor
        let builder = HKWorkoutBuilder(healthStore: store, configuration: config, device: nil)
        try await builder.beginCollection(at: w.start)
        if w.meters > 0 {
            let distance = HKQuantitySample(type: HKQuantityType(.distancePaddleSports),
                                            quantity: HKQuantity(unit: .meter(), doubleValue: w.meters), start: w.start, end: w.end)
            try await builder.addSamples([distance])
        }
        try await builder.addMetadata([HKMetadataKeyExternalUUID: "tagvaa-" + outing, HKMetadataKeyIndoorWorkout: false])
        try await builder.endCollection(at: w.end)
        guard let workout = try await builder.finishWorkout() else { throw HealthError.notSaved }
        guard !w.route.isEmpty else { return }
        let route = HKWorkoutRouteBuilder(healthStore: store, device: nil)
        let locations = w.route.map {
            CLLocation(coordinate: CLLocationCoordinate2D(latitude: $0.lat, longitude: $0.lon), altitude: 0,
                       horizontalAccuracy: 5, verticalAccuracy: -1, timestamp: $0.time)
        }
        for start in stride(from: 0, to: locations.count, by: 500) {
            try await route.insertRouteData(Array(locations[start..<min(start + 500, locations.count)]))
        }
        _ = try await route.finishRoute(with: workout, metadata: nil)
    }
}
