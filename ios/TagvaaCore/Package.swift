// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "TagvaaCore",
    platforms: [.iOS(.v17), .macOS(.v14)],
    products: [.library(name: "TagvaaCore", targets: ["TagvaaCore"])],
    targets: [
        .target(name: "TagvaaCore"),
        .testTarget(name: "TagvaaCoreTests", dependencies: ["TagvaaCore"]),
    ]
)
