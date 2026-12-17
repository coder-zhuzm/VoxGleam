import AppKit
import CoreGraphics
import Foundation

guard CommandLine.arguments.count == 2 else { exit(2) }
let appURL = URL(fileURLWithPath: CommandLine.arguments[1], isDirectory: true).resolvingSymlinksInPath()
let id = "app.voxgleam.desktop"
func matches(_ candidate: NSRunningApplication) -> Bool {
    guard let u = candidate.bundleURL?.resolvingSymlinksInPath() else { return false }
    return u.path == appURL.path
}
guard appURL.lastPathComponent == "VoxGleam.app",
      Bundle(url: appURL)?.bundleIdentifier == id,
      NSRunningApplication.runningApplications(withBundleIdentifier: id).isEmpty
else { print("Fresh runner or exact application precondition failed"); exit(2) }

func window(_ pid: pid_t) -> Bool {
    let rows = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]]
    return rows?.contains { row in
        (row[kCGWindowOwnerPID as String] as? NSNumber)?.int32Value == pid &&
        (row[kCGWindowLayer as String] as? NSNumber)?.intValue == 0
    } ?? false
}
func wait(for seconds: TimeInterval, until predicate: () -> Bool) {
    let deadline = ProcessInfo.processInfo.systemUptime + seconds
    while !predicate(), ProcessInfo.processInfo.systemUptime < deadline {
        RunLoop.main.run(until: Date().addingTimeInterval(0.08))
    }
}
let command = Process()
command.executableURL = URL(fileURLWithPath: "/usr/bin/open")
command.arguments = ["-n", appURL.path]
try command.run()
var app: NSRunningApplication?
wait(for: 20) {
    app = NSRunningApplication.runningApplications(withBundleIdentifier: id).first(where: matches)
    if let app { return window(app.processIdentifier) }
    return false
}
guard let app, app.processIdentifier > 0 else {
    print("No matching application process via regular LaunchServices; open still running=\(command.isRunning)")
    exit(3)
}
let visible = !app.isTerminated && window(app.processIdentifier)
print("Exact local application opened; matching live app=\(!app.isTerminated) visible window=\(visible)")
if !app.isTerminated {
    let sent = app.terminate()
    wait(for: 8) { app.isTerminated }
    print("Graceful close request sent=\(sent), terminated=\(app.isTerminated)")
}
exit(visible && app.isTerminated ? 0 : 4)
