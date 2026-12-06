// Live Remote (macOS): the installer, its status screen and the helper's home.
//
// Contents/MacOS/Live Remote   this app (SwiftUI)
// Contents/MacOS/Live Remote Helper  the helper (helper/), started by launchd as this user's agent (lrsetup writes its plist)
// Contents/MacOS/lrsetup       the installer's core (install/core, Go): installs, updates, removes and checks
// Contents/Resources/payload   what it installs: the LiveRemote script, the MPC's programs, the launcher plugin
// All three programs carry the same signature (install/signing): macOS asks Local Network once for all of them and
// keeps the answer across updates.
import AppKit
import Foundation

let argv = CommandLine.arguments
if let i = argv.firstIndex(of: "--snapshots"), i + 1 < argv.count {
    MainActor.assumeIsolated { Snapshots.run(dir: argv[i + 1], find: argv.contains("--find")) }
}
LiveRemoteApp.main()
