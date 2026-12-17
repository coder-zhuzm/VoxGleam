import AppKit
import CoreGraphics
import Foundation

guard CommandLine.arguments.count == 2 else { exit(2) }
let url = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true).resolvingSymlinksInPath()
let deadline = Date().addingTimeInterval(20)
var found: NSRunningApplication?
while Date() < deadline && found == nil {
    found = NSRunningApplication.runningApplications(withBundleIdentifier: "app.voxgleam.desktop.rack-capture-test").first(where: {
        $0.bundleURL?.resolvingSymlinksInPath().path == url.path &&
        !$0.isTerminated
    })
    if found == nil { RunLoop.main.run(until: Date().addingTimeInterval(0.1)) }
}
guard let running = found else { print("Expected locally built app not observed"); exit(3) }
func appWindow() -> Bool {
    let items = CGWindowListCopyWindowInfo([.optionAll, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]]
    return items?.contains { item in
        (item[kCGWindowOwnerPID as String] as? NSNumber)?.int32Value == running.processIdentifier &&
        (item[kCGWindowLayer as String] as? NSNumber)?.intValue == 0
    } ?? false
}
let pending = Date().addingTimeInterval(10)
while Date() < pending && !running.isTerminated && !appWindow() {
    RunLoop.main.run(until: Date().addingTimeInterval(0.1))
}
let window = appWindow()
let quitRequested = running.terminate()
let quitDeadline = Date().addingTimeInterval(6)
while Date() < quitDeadline && !running.isTerminated {
    RunLoop.main.run(until: Date().addingTimeInterval(0.1))
}
print("Local app window=\(window) quitRequested=\(quitRequested) terminated=\(running.isTerminated)")
exit(window && quitRequested && running.isTerminated ? 0 : 4)
