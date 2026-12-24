// swift-tools-version:5.9
import PackageDescription

let package = Package(
    name: "LedBridgeCore",
    platforms: [.macOS(.v13), .iOS(.v16)],
    products: [.library(name: "LedBridgeCore", targets: ["LedBridgeCore"])],
    dependencies: [
        .package(url: "https://github.com/apple/swift-nio.git", from: "2.65.0"),
        .package(url: "https://github.com/apple/swift-nio-ssl.git", from: "2.27.0"),
        .package(url: "https://github.com/apple/swift-certificates.git", from: "1.5.0"),
        .package(url: "https://github.com/apple/swift-asn1.git", from: "1.1.0"),
        .package(url: "https://github.com/apple/swift-crypto.git", "3.0.0"..<"5.0.0"),
    ],
    targets: [
        .target(
            name: "LedBridgeCore",
            dependencies: [
                .product(name: "NIOCore", package: "swift-nio"),
                .product(name: "NIOPosix", package: "swift-nio"),
                .product(name: "NIOHTTP1", package: "swift-nio"),
                .product(name: "NIOSSL", package: "swift-nio-ssl"),
                .product(name: "X509", package: "swift-certificates"),
                .product(name: "SwiftASN1", package: "swift-asn1"),
                .product(name: "Crypto", package: "swift-crypto"),
            ],
            // Copied from protocol/data by generate.sh.
            resources: [.copy("families.json")]),
        .testTarget(
            name: "LedBridgeCoreTests",
            dependencies: ["LedBridgeCore"]),
    ]
)
