import AppKit
import CoreGraphics
import Foundation

guard CommandLine.arguments.count == 2 else { exit(2) }
let url = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true).resolvingSymlinksInPath()
guard url.lastPathComponent == "VoxGleam.app",
      Bundle(url: url)?.bundleIdentifier == "app.voxgleam.desktop",
      NSRunningApplication.runningApplications(withBundleIdentifier: "app.voxgleam.desktop").isEmpty
else { print("LS probe refused unexpected app or already-running app"); exit(2) }

let config = NSWorkspace.OpenConfiguration()
config.activates = false
config.addsToRecentItems = false
config.createsNewApplicationInstance = true
config.allowsRunningApplicationSubstitution = false
// Report errors without dialogs. This does not grant consent or change policy.
config.promptsUserIfNeeded = false
var done = false
var running: NSRunningApplication?
var failure: NSError?
NSWorkspace.shared.openApplication(at: url, configuration: config) { app, error in
    DispatchQueue.main.async {
        running = app
        failure = error as NSError?
        done = true
    }
}
func wait(for seconds: TimeInterval, until predicate: () -> Bool) {
    let deadline = Date().addingTimeInterval(seconds)
    while !predicate(), Date() < deadline {
        RunLoop.main.run(until: Date().addingTimeInterval(0.08))
    }
}
wait(for: 18) { done }
guard done else { print("LS timed out (no GUI or denial proven)"); exit(3) }
if let error = failure {
    print("LS rejected domain=\(error.domain) code=\(error.code) description=\(error.localizedDescription)")
    if let inner = error.userInfo[NSUnderlyingErrorKey] as? NSError {
        print("LS underlying domain=\(inner.domain) code=\(inner.code) description=\(inner.localizedDescription)")
    }
    exit(4)
}
guard let app = running, app.bundleIdentifier == "app.voxgleam.desktop", app.processIdentifier > 0 else {
    print("LS returned no attributable app process"); exit(5)
}
func attributableWindow(_ pid: pid_t) -> Bool {
    let rows = CGWindowListCopyWindowInfo([.optionAll, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]]
    return rows?.contains { row in
        (row[kCGWindowOwnerPID as String] as? NSNumber)?.int32Value == pid &&
        (row[kCGWindowLayer as String] as? NSNumber)?.intValue == 0
    } ?? false
}
wait(for: 8) { app.isTerminated || attributableWindow(app.processIdentifier) }
let alive = !app.isTerminated
let window = alive && attributableWindow(app.processIdentifier)
print("LS opened own app alive=\(alive) window=\(window) translocated=\(app.bundleURL?.path.contains("AppTranslocation") ?? false)")
// Only close the exact application returned by our call.
if alive {
    let quitSent = app.terminate()
    wait(for: 6) { app.isTerminated }
    print("LS graceful requestSent=\(quitSent) terminated=\(app.isTerminated)")
}
exit(window && app.isTerminated ? 0 : 6)
