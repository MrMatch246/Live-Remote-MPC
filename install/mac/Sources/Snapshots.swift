// Development: every page of the window rendered to PNG with the real checks of this Mac (no screen recording
// permission: the app draws its own window). Usage: "Live Remote" --snapshots <dir> [--find]
import AppKit
import SwiftUI

@MainActor
enum Snapshots {
    /// a view drawn in a window of the given size, its whole frame (title bar included) at twice the size
    static func render(_ view: AnyView, size: NSSize, title: String, to url: URL) async {
        let host = NSHostingView(rootView: view)
        let win = NSWindow(contentRect: NSRect(origin: .zero, size: size), styleMask: [.titled, .closable, .miniaturizable],
                           backing: .buffered, defer: false)
        win.title = title
        win.isReleasedWhenClosed = false
        win.appearance = NSAppearance(named: .aqua)
        win.contentView = host
        host.layoutSubtreeIfNeeded()
        try? await Task.sleep(nanoseconds: 800_000_000)
        host.layoutSubtreeIfNeeded()
        let frame = win.contentView?.superview ?? host
        let b = frame.bounds
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(b.width * 2), pixelsHigh: Int(b.height * 2),
                                         bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                         colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return }
        rep.size = b.size
        frame.cacheDisplay(in: b, to: rep)
        try? rep.representation(using: .png, properties: [:])?.write(to: url)
        win.close()
    }

    #if LR_DEV
    static func readme(model: SetupModel, dir: String) async {
        let u = { (n: String) in URL(fileURLWithPath: dir).appendingPathComponent(n) }
        func page(_ p: Page) -> AnyView {
            AnyView(ContentView().environmentObject(model).tint(.accentOrange))
        }
        model.page = .welcome
        await render(page(.welcome), size: NSSize(width: 900, height: 640), title: "Live Remote", to: u("installer.png"))
        model.page = .status
        await render(page(.status), size: NSSize(width: 900, height: 1440), title: "Live Remote", to: u("installer_status.png"))
        model.ssh = Demo.ssh
        await render(AnyView(SSHSheet().environmentObject(model).tint(.accentOrange)
                                .background(Color(nsColor: .windowBackgroundColor))),
                     size: NSSize(width: 620, height: 690), title: "", to: u("installer_ssh.png"))
    }
    #endif

    static func run(dir: String, find: Bool) {
        let app = NSApplication.shared
        app.setActivationPolicy(.prohibited)
        let model = SetupModel()
        Task { @MainActor in
            for _ in 0..<300 where model.report == nil || model.mpcReport == nil || model.checking {
                try? await Task.sleep(nanoseconds: 100_000_000)
            }
            if find { await model.find() }
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            #if LR_DEV
            if Demo.on {   // the README's pictures of the installer: the demo state, light, at twice the size
                await readme(model: model, dir: dir)
                exit(0)
            }
            #endif
            for appearance in [NSAppearance.Name.aqua, .darkAqua] {
                for page in Page.allCases {
                    model.page = page
                    let view = ContentView().environmentObject(model).tint(.accentOrange).frame(width: 900, height: 640)
                    let host = NSHostingView(rootView: view)
                    host.frame = NSRect(x: 0, y: 0, width: 900, height: 640)
                    let win = NSWindow(contentRect: host.frame, styleMask: [.titled, .fullSizeContentView], backing: .buffered, defer: false)
                    win.isReleasedWhenClosed = false
                    win.appearance = NSAppearance(named: appearance)
                    win.contentView = host
                    host.layoutSubtreeIfNeeded()
                    try? await Task.sleep(nanoseconds: 400_000_000)
                    host.layoutSubtreeIfNeeded()
                    guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { continue }
                    host.cacheDisplay(in: host.bounds, to: rep)
                    let name = String(format: "%02d-%@%@.png", page.rawValue, page.title.replacingOccurrences(of: " ", with: ""), appearance == .darkAqua ? "-dark" : "")
                    try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent(name))
                    win.close()
                }
            }
            // the sheets, with example SSH settings (no MPC needed)
            let keys = [SSHKey(type: "ssh-ed25519", comment: "me@laptop", ours: false),
                        SSHKey(type: "ssh-ed25519", comment: "Live Remote on this Mac", ours: true)]
            let home = NSHomeDirectory()
            let open = SSHAccess(mode: "open", keys: keys, ours: true, orig: true, left_open: false, host: nil, suggest: "mpc",
                                 key_file: home + "/Library/Application Support/LiveRemote/mpc_key", address: "192.0.2.10")
            var locked = open
            locked.mode = "key-only"
            locked.host = "mpc"
            let sheets: [(String, SSHAccess, AnyView)] = [
                ("ssh-open", open, AnyView(SSHSheet())), ("ssh-keyonly", locked, AnyView(SSHSheet())),
                ("uninstall-keyonly", locked, AnyView(UninstallSheet())),
            ]
            for appearance in [NSAppearance.Name.aqua, .darkAqua] {
                for (name, access, sheet) in sheets {
                    model.ssh = access
                    let host = NSHostingView(rootView: sheet.environmentObject(model).tint(.accentOrange)
                        .background(Color(nsColor: .windowBackgroundColor)))
                    host.frame = NSRect(origin: .zero, size: host.fittingSize)
                    let win = NSWindow(contentRect: host.frame, styleMask: [.titled, .fullSizeContentView], backing: .buffered, defer: false)
                    win.isReleasedWhenClosed = false
                    win.appearance = NSAppearance(named: appearance)
                    win.contentView = host
                    try? await Task.sleep(nanoseconds: 800_000_000)
                    host.frame = NSRect(origin: .zero, size: host.fittingSize)
                    win.setContentSize(host.frame.size)
                    host.layoutSubtreeIfNeeded()
                    guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { continue }
                    host.cacheDisplay(in: host.bounds, to: rep)
                    let file = "sheet-" + name + (appearance == .darkAqua ? "-dark" : "") + ".png"
                    try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent(file))
                    win.close()
                }
            }
            exit(0)
        }
        app.run()
    }
}
