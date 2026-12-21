import Foundation

@main struct OfflineChecks {
    static func main() throws {
        let tests = ProtocolTests()
        try tests.testImage()
        try tests.testModesAndHeader()
        try tests.testXZ01ValidationAndSelection()
        try tests.testDelta()
        try tests.testWindow()
        try tests.testBackpressureRecovery()
        tests.testMalformedStatus()
        tests.testReverseOrder()
        tests.testInitialLinkRetry()
        print("PASS: ESP image, full encodings/XZ01, sidecar validation/fallback, delta, window/sequence, backpressure recovery, status, RV01 UUID, limited pre-BEGIN reconnect")
    }
}
