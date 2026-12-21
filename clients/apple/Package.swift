// swift-tools-version: 5.9
import PackageDescription

let package = Package(
    name: "FastOTA",
    platforms: [.macOS(.v13), .iOS(.v16)],
    products: [
        .library(name: "FastOTAKit", targets: ["FastOTAKit"]),
        .executable(name: "fastota", targets: ["Sender"]),
        .executable(name: "FastOTA", targets: ["Desktop"])
    ],
    targets: [
        .target(name: "FastOTAKit"),
        .executableTarget(name: "Sender", dependencies: ["FastOTAKit"]),
        .executableTarget(name: "Desktop", dependencies: ["FastOTAKit"]),
        .testTarget(name: "FastOTATests", dependencies: ["FastOTAKit"])
    ]
)
