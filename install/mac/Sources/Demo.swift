// Development builds only (build.sh --dev compiles with LR_DEV): a demo state with made-up, all-ok checks and SSH
// settings, for the README's pictures. "Live Remote" --demo [--page N] [--demo-ssh]: nothing is read from this Mac,
// lrsetup is never run, and no address, name or path of this Mac appears.
#if LR_DEV
import Foundation

enum Demo {
    static let on = CommandLine.arguments.contains("--demo")
    static let showSSH = CommandLine.arguments.contains("--demo-ssh")
    static let version = "1.0.0"

    private static func ok(_ id: String, _ title: String, _ detail: String) -> Check {
        Check(id: id, title: title, state: .ok, detail: detail, fix: nil)
    }

    static let ssh = SSHAccess(mode: "open", keys: [SSHKey(type: "ssh-ed25519", comment: "Live Remote on Studio Mac", ours: true)],
                               ours: true, orig: true, left_open: false, host: nil, suggest: "mpc",
                               key_file: "~/Library/Application Support/LiveRemote/mpc_key", address: "")

    static let report = Report(version: version, groups: [
        CheckGroup(id: "computer", title: "This Mac", checks: [
            ok("app", "Live Remote app", "/Applications/Live Remote.app (\(version))"),
            ok("helper", "Live Remote helper", "running (\(version))"),
            ok("ports", "MIDI ports", "\"Live Remote\" and \"Live Remote Devices\""),
            ok("script", "LiveRemote script", "installed (\(version))"),
        ]),
        CheckGroup(id: "live", title: "Ableton Live", checks: [
            ok("surface", "Control Surface LiveRemote", "selected"),
            ok("push2", "Control Surface Push2 (device pages)", "loaded"),
            ok("pads", "MIDI input Live Remote (pads)", "Track on"),
            ok("link", "Link", "on"),
        ]),
        CheckGroup(id: "permissions", title: "Permissions", checks: [
            ok("lnlive", "Local Network: Ableton Live", "allowed (Link and audio from Live)"),
            ok("lnapp", "Local Network: Live Remote", "allowed"),
        ]),
        CheckGroup(id: "mpc", title: "MPC", checks: [
            ok("reach", "MPC", "MPC One+, this computer's key works"),
            Check(id: "ssh", title: "SSH access to the MPC", state: .ok,
                  detail: "key-only (2 keys: me@laptop, Live Remote on Studio Mac (this computer))",
                  fix: FixAction(id: "ssh-choice", label: "Change…", args: "mpc ssh status", url: nil, steps: nil)),
            ok("files", "Live Remote on the MPC", "installed (\(version))"),
            ok("plugin", "Launcher plugin", "on the SD card (load the effect Live Remote, switch Start on)"),
            ok("running", "Live Remote on the MPC", "running"),
            ok("net", "MPC and computer connected", "the helper hears the MPC"),
            ok("audio", "Audio from Live", "arriving (Link Audio)"),
        ]),
    ], summary: .ok)
}
#endif
