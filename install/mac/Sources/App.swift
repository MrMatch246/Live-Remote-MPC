// The installer's window: a guided setup (one page per part of the chain, each verified before moving on) whose
// last page is the status of everything; the same window updates and removes Live Remote.
import AppKit
import SwiftUI

struct LiveRemoteApp: App {
    @StateObject private var model = SetupModel()

    var body: some Scene {
        Window("Live Remote", id: "main") {
            ContentView()
                .environmentObject(model)
                .frame(minWidth: 860, idealWidth: 900, minHeight: 600, idealHeight: 640)
                .tint(.accentOrange)
        }
        .windowResizability(.contentMinSize)
        .commands {
            CommandGroup(replacing: .newItem) {}
            CommandGroup(after: .appInfo) {
                Button("Uninstall Live Remote…") { model.showUninstall = true }
            }
        }
    }
}

extension Color {
    static let accentOrange = Color(red: 1.0, green: 0.69, blue: 0.23)
}

enum Page: Int, CaseIterable, Identifiable {
    case welcome, computer, mpc, live, permissions, status
    var id: Int { rawValue }
    var title: String {
        switch self {
        case .welcome: return "Welcome"
        case .computer: return "This Mac"
        case .mpc: return "MPC"
        case .live: return "Ableton Live"
        case .permissions: return "Permissions"
        case .status: return "Status"
        }
    }
    var symbol: String {
        switch self {
        case .welcome: return "hand.wave"
        case .computer: return "desktopcomputer"
        case .mpc: return "square.grid.4x3.fill"
        case .live: return "waveform"
        case .permissions: return "lock.shield"
        case .status: return "checklist"
        }
    }
    var group: String? {
        switch self {
        case .computer: return "computer"
        case .mpc: return "mpc"
        case .live: return "live"
        case .permissions: return "permissions"
        default: return nil
        }
    }
}

@MainActor
final class SetupModel: ObservableObject {
    @Published var page: Page = .welcome
    @Published var report: Report?
    @Published var mpcReport: CheckGroup?
    @Published var checking = false
    @Published var running = false
    @Published var progress: [ProgressLine] = []
    @Published var candidates: [Candidate] = []
    @Published var finding = false
    @Published var searched = false
    @Published var address = ""
    @Published var version = ""
    @Published var showUninstall = false
    @Published var uninstalled = false
    @Published var ssh: SSHAccess?          // the MPC's SSH access, read for the SSH and uninstall sheets
    @Published var sshLoading = false
    @Published var showSSH = false
    private var timer: Timer?

    /// the installed copy (Applications), if any
    static var installedURL: URL? {
        for d in ["/Applications", NSHomeDirectory() + "/Applications"] {
            let u = URL(fileURLWithPath: d).appendingPathComponent("Live Remote.app")
            if FileManager.default.fileExists(atPath: u.appendingPathComponent("Contents/Info.plist").path) { return u }
        }
        return nil
    }
    /// this window runs from the installed copy: network steps only from there (macOS asks Local Network per
    /// program path, once, for the copy in Applications)
    var isInstalledCopy: Bool {
        #if LR_DEV
        if Demo.on { return true }
        #endif
        guard let i = Self.installedURL else { return false }
        return i.resolvingSymlinksInPath().path == Bundle.main.bundleURL.resolvingSymlinksInPath().path
    }

    /// continue in the installed copy, on the given page
    func continueInstalled(page: Page) {
        guard let i = Self.installedURL else { return }
        let cfg = NSWorkspace.OpenConfiguration()
        cfg.arguments = ["--page", String(page.rawValue)]
        cfg.createsNewApplicationInstance = true
        NSWorkspace.shared.openApplication(at: i, configuration: cfg) { _, _ in
            DispatchQueue.main.async { NSApp.terminate(nil) }
        }
    }

    init() {
        if let i = CommandLine.arguments.firstIndex(of: "--page"), i + 1 < CommandLine.arguments.count,
           let n = Int(CommandLine.arguments[i + 1]), let p = Page(rawValue: n) { page = p }
        Task {
            version = await Engine.shared.version()
            await refresh(mpc: true)
            if let a = loadAddress() { address = a }
            #if LR_DEV
            if Demo.showSSH { openSSHChoice() }
            #endif
        }
        timer = Timer.scheduledTimer(withTimeInterval: 4, repeats: true) { [weak self] _ in
            Task { @MainActor in
                guard let self, !self.running, !self.checking else { return }
                if [.live, .permissions].contains(self.page) { await self.refresh(mpc: false) }
            }
        }
    }

    func loadAddress() -> String? {
        #if LR_DEV
        if Demo.on { return nil }
        #endif
        let url = FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/Application Support/LiveRemote/settings.json")
        guard let d = try? Data(contentsOf: url),
              let o = try? JSONSerialization.jsonObject(with: d) as? [String: Any] else { return nil }
        return o["mpc"] as? String
    }

    var installedVersion: String? {
        report?.group("computer")?.checks.first { $0.id == "app" && $0.state != .fail }.map { _ in version }
    }

    func refresh(mpc: Bool) async {
        checking = true
        if let r = await Engine.shared.status(mpc: mpc) {
            if mpc { mpcReport = r.group("mpc") }
            report = r
        }
        checking = false
    }

    func group(_ id: String) -> CheckGroup? {
        id == "mpc" ? mpcReport : report?.group(id)
    }

    func worst(_ id: String) -> CheckState? {
        guard let g = group(id) else { return nil }
        let order: [CheckState] = [.ok, .info, .wait, .warn, .unknown, .fail]
        return g.checks.map(\.state).max { order.firstIndex(of: $0)! < order.firstIndex(of: $1)! }
    }

    func runStep(_ args: [String], thenMPC: Bool = false) async -> Bool {
        running = true
        progress = []
        let ok = await Engine.shared.step(args) { [weak self] line in
            guard let self else { return }
            if let i = self.progress.lastIndex(where: { $0.step == line.step && $0.state == .wait }) {
                self.progress[i] = line
            } else {
                self.progress.append(line)
            }
        }
        running = false
        await refresh(mpc: thenMPC)
        return ok
    }

    func find() async {
        finding = true
        candidates = await Engine.shared.findMPCs()
        finding = false
        searched = true
        if address.isEmpty, let first = candidates.first(where: { $0.is_mpc }) { address = first.ip }
    }

    func perform(_ fix: FixAction) {
        switch fix.id {
        case "run":
            guard let a = fix.args else { return }
            Task { _ = await runStep(a.split(separator: " ").map(String.init), thenMPC: a.contains("mpc") || page == .status) }
        case "open":
            guard let u = fix.url else { return }
            if u.hasPrefix("/") { NSWorkspace.shared.open(URL(fileURLWithPath: u)) } else if let url = URL(string: u) { NSWorkspace.shared.open(url) }
        case "find-mpc":
            page = .mpc
        case "ssh-choice":
            openSSHChoice()
        default:
            break
        }
    }

    func loadSSH() async {
        sshLoading = true
        ssh = await Engine.shared.sshStatus()
        sshLoading = false
    }

    func openSSHChoice() {
        ssh = nil
        showSSH = true
        Task { await loadSSH() }
    }

    /// right after pairing: the choice, unless SSH is key-only already or the user chose to leave it open
    func offerSSHChoice() async {
        await loadSSH()
        if let a = ssh, a.isOpen, !a.left_open { showSSH = true }
    }

    func sshStep(_ args: [String]) async {
        _ = await runStep(["mpc", "ssh"] + args, thenMPC: true)
        await loadSSH()
    }

    /// the public keys in ~/.ssh
    static func publicKeyFiles() -> [String] {
        let d = NSHomeDirectory() + "/.ssh"
        return ((try? FileManager.default.contentsOfDirectory(atPath: d)) ?? [])
            .filter { $0.hasSuffix(".pub") }.sorted().map { d + "/" + $0 }
    }

    /// the chosen key as a file for lrsetup: a file in ~/.ssh, or the pasted text written to a temporary one
    static func keyFile(choice: String, pasted: String) -> String? {
        switch choice {
        case "": return nil
        case "paste":
            let u = FileManager.default.temporaryDirectory.appendingPathComponent("live-remote-key.pub")
            guard (try? pasted.trimmingCharacters(in: .whitespacesAndNewlines).appending("\n").write(to: u, atomically: true, encoding: .utf8)) != nil else { return nil }
            return u.path
        default: return choice
        }
    }

    func uninstall(mpc: Bool, purge: Bool, ssh choice: String?) async {
        var a = ["uninstall", mpc ? "all" : "computer"]
        if purge { a.append("--purge") }
        if let c = choice { a += ["--ssh", c] }
        _ = await runStep(a)
        uninstalled = true
    }
}

// MARK: - Window

struct ContentView: View {
    @EnvironmentObject var model: SetupModel

    var body: some View {
        HStack(spacing: 0) {
            Sidebar()
            Divider()
            VStack(spacing: 0) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 22) {
                        switch model.page {
                        case .welcome: WelcomePage()
                        case .computer: ComputerPage()
                        case .mpc: MPCPage()
                        case .live: LivePage()
                        case .permissions: PermissionsPage()
                        case .status: StatusPage()
                        }
                    }
                    .padding(32)
                    .frame(maxWidth: 720, alignment: .leading)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                Divider()
                FooterBar()
            }
            .background(Color(nsColor: .windowBackgroundColor))
        }
        .sheet(isPresented: $model.showUninstall) { UninstallSheet() }
        .background(EmptyView().sheet(isPresented: $model.showSSH) { SSHSheet() })
    }
}

struct Sidebar: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 8) {
                Image(nsImage: NSApp.applicationIconImage).resizable().frame(width: 28, height: 28)
                Text("Live Remote").font(.headline)
            }
            .padding(.horizontal, 12).padding(.top, 18).padding(.bottom, 14)
            ForEach(Page.allCases) { p in
                Button { model.page = p; if p == .status { Task { await model.refresh(mpc: true) } } } label: {
                    HStack(spacing: 10) {
                        Image(systemName: p.symbol).frame(width: 20)
                            .foregroundStyle(model.page == p ? Color.accentOrange : .secondary)
                        Text(p.title).foregroundStyle(.primary)
                        Spacer()
                        if let g = p.group, let s = model.worst(g) { StateIcon(state: s, small: true) }
                    }
                    .padding(.horizontal, 10).padding(.vertical, 7)
                    .background(RoundedRectangle(cornerRadius: 7).fill(model.page == p ? Color.secondary.opacity(0.16) : .clear))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
            Spacer()
            Text(model.version.isEmpty ? "" : "Version \(model.version)")
                .font(.caption2).foregroundStyle(.tertiary).lineLimit(2).padding(12)
        }
        .padding(.horizontal, 8)
        .frame(width: 220)
        .background(ZStack { Color(nsColor: .windowBackgroundColor); Color.primary.opacity(0.035) })
    }
}

struct FooterBar: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        HStack {
            if model.page != .welcome {
                Button("Back") { model.page = Page(rawValue: model.page.rawValue - 1)! }
                    .keyboardShortcut(.cancelAction)
            }
            Spacer()
            if model.running || model.checking {
                ProgressView().controlSize(.small)
                Text(model.running ? "Working…" : "Checking…").foregroundStyle(.secondary).font(.callout)
            }
            if model.page != .status {
                Button(model.page == .welcome ? "Begin" : "Continue") {
                    let next = Page(rawValue: model.page.rawValue + 1)!
                    model.page = next
                    if next == .status { Task { await model.refresh(mpc: true) } }
                }
                .keyboardShortcut(.defaultAction)
                .disabled(model.running)
            }
        }
        .padding(.horizontal, 20).padding(.vertical, 12)
        .background(.bar)
    }
}

// MARK: - Building blocks

struct PageHeader: View {
    let title: String
    let text: String
    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.system(size: 26, weight: .semibold))
            Text(text).font(.body).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }
}

struct StateIcon: View {
    let state: CheckState
    var small = false
    var body: some View {
        let (name, color): (String, Color) = {
            switch state {
            case .ok: return ("checkmark.circle.fill", .green)
            case .info: return ("info.circle", .secondary)
            case .wait: return ("clock", .secondary)
            case .warn: return ("exclamationmark.triangle.fill", .orange)
            case .fail: return ("xmark.circle.fill", .red)
            case .unknown: return ("questionmark.circle", .secondary)
            }
        }()
        Image(systemName: name).foregroundStyle(color).font(small ? .callout : .title3)
    }
}

struct CheckRow: View {
    @EnvironmentObject var model: SetupModel
    let check: Check
    @State private var showSteps = false
    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(alignment: .firstTextBaseline, spacing: 12) {
                StateIcon(state: check.state)
                VStack(alignment: .leading, spacing: 3) {
                    Text(check.title).font(.headline)
                    Text(check.detail).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                        .textSelection(.enabled)
                }
                Spacer(minLength: 12)
                if let f = check.fix, check.state != .ok || f.id == "ssh-choice" {
                    if f.id == "steps" {
                        Button(showSteps ? "Hide" : f.label) { showSteps.toggle() }
                    } else {
                        Button(f.label) { model.perform(f) }.disabled(model.running)
                    }
                }
            }
            if let s = check.fix?.steps, check.state != .ok, showSteps || check.fix?.id != "steps" {
                StepsBox(text: s).padding(.leading, 34)
            }
        }
        .padding(.vertical, 6)
    }
}

struct StepsBox: View {
    let text: String
    var body: some View {
        Text(text)
            .font(.callout)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(12)
            .background(RoundedRectangle(cornerRadius: 8).fill(Color.secondary.opacity(0.08)))
            .textSelection(.enabled)
    }
}

struct GroupCard: View {
    let group: CheckGroup?
    var title: String? = nil
    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if let t = title ?? group?.title { Text(t).font(.title3.weight(.semibold)).padding(.bottom, 4) }
            if let g = group {
                ForEach(Array(g.checks.enumerated()), id: \.offset) { i, c in
                    if i > 0 { Divider() }
                    CheckRow(check: c)
                }
            } else {
                HStack { ProgressView().controlSize(.small); Text("Checking…").foregroundStyle(.secondary) }
            }
        }
        .padding(18)
        .background(RoundedRectangle(cornerRadius: 12).fill(.background).shadow(color: .black.opacity(0.06), radius: 3, y: 1))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(Color.secondary.opacity(0.15)))
    }
}

struct ProgressList: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        if !model.progress.isEmpty {
            VStack(alignment: .leading, spacing: 6) {
                ForEach(model.progress) { l in
                    HStack(alignment: .firstTextBaseline, spacing: 10) {
                        if l.state == .wait { ProgressView().controlSize(.mini).frame(width: 16) } else { StateIcon(state: l.state, small: true).frame(width: 16) }
                        Text(l.detail).font(.callout).fixedSize(horizontal: false, vertical: true).textSelection(.enabled)
                    }
                }
            }
            .padding(14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 10).fill(Color.secondary.opacity(0.07)))
        }
    }
}

// MARK: - Pages

struct WelcomePage: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        VStack(alignment: .leading, spacing: 18) {
            HStack(spacing: 16) {
                Image(systemName: "square.grid.4x3.fill")
                    .font(.system(size: 44)).foregroundStyle(Color.accentOrange)
                PageHeader(title: "Live Remote", text: "Your MPC as a remote for Ableton Live: its screen, pads, Q-Links and keys play and edit the Set, and Live's audio comes out of the MPC.")
            }
            Text("This assistant sets up every part and checks each one before it moves on. Run it again at any time to update or to see whether everything still works.")
                .foregroundStyle(.secondary)
            VStack(alignment: .leading, spacing: 12) {
                Bullet(symbol: "desktopcomputer", title: "This Mac", text: "the Live Remote helper and the LiveRemote script for Live")
                Bullet(symbol: "square.grid.4x3.fill", title: "The MPC", text: "Live Remote and its launcher plugin, over the network")
                Bullet(symbol: "waveform", title: "Ableton Live", text: "two Control Surfaces and one MIDI switch, set once in Live's Settings")
                Bullet(symbol: "lock.shield", title: "Permissions", text: "Local Network for Live and for Live Remote; a firewall must let both use the local network")
            }
            .padding(18)
            .background(RoundedRectangle(cornerRadius: 12).fill(Color.secondary.opacity(0.07)))
            if let r = model.report {
                HStack(spacing: 8) {
                    StateIcon(state: r.summary, small: true)
                    Text(r.summary == .ok ? "Everything is set up." : "Things to do are marked in the list on the left.")
                        .foregroundStyle(.secondary)
                    Spacer()
                    Button("Show status") { model.page = .status; Task { await model.refresh(mpc: true) } }
                }
            }
        }
    }
}

struct Bullet: View {
    let symbol: String, title: String, text: String
    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 12) {
            Image(systemName: symbol).frame(width: 22).foregroundStyle(Color.accentOrange)
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.headline)
                Text(text).foregroundStyle(.secondary)
            }
        }
    }
}

struct ComputerPage: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        PageHeader(title: "This Mac", text: "The Live Remote app goes to Applications, its helper starts with your login and runs in the background, and the LiveRemote script goes into Live's User Library. Installing again updates them.")
        HStack {
            Button(model.worst("computer") == .ok ? "Install again" : "Install on this Mac") {
                Task {
                    let ok = await model.runStep(["install", "computer"])
                    if ok && !model.isInstalledCopy { model.continueInstalled(page: .mpc) }
                }
            }
            .controlSize(.large).buttonStyle(.borderedProminent).disabled(model.running)
            Text("macOS shows a notice that Live Remote added a background item: that is the helper.").font(.callout).foregroundStyle(.secondary)
        }
        ProgressList()
        GroupCard(group: model.group("computer"))
    }
}

struct MPCPage: View {
    @EnvironmentObject var model: SetupModel
    @State private var confirmRestart = false
    var body: some View {
        PageHeader(title: "MPC", text: "Live Remote is copied to the MPC over your network. The MPC and this Mac must be on the same network.")
        if !model.isInstalledCopy {
            StepsBox(text: "Install on this Mac first: Live Remote then continues from Applications, the copy macOS asks about the local network.")
        }
        StepsBox(text: "On the MPC: Menu > Preferences > Enhancements: switch Developer Panel on.\nIt starts the MPC's SSH server, which this installer uses. Your projects and settings stay untouched.")
        HStack(spacing: 10) {
            Button(model.finding ? "Searching…" : "Find the MPC") { Task { await model.find() } }
                .disabled(model.finding || model.running || !model.isInstalledCopy)
            TextField("Address, e.g. 192.168.1.20", text: $model.address)
                .textFieldStyle(.roundedBorder).frame(width: 220)
            Button("Connect") {
                Task {
                    if await model.runStep(["mpc", "use", model.address], thenMPC: true) { await model.offerSSHChoice() }
                }
            }
                .disabled(model.address.isEmpty || model.running || !model.isInstalledCopy)
        }
        if !model.candidates.isEmpty {
            VStack(alignment: .leading, spacing: 6) {
                ForEach(model.candidates) { c in
                    Button {
                        model.address = c.ip
                    } label: {
                        HStack {
                            Image(systemName: c.is_mpc ? "square.grid.4x3.fill" : "network").frame(width: 20)
                            Text(c.ip).monospacedDigit()
                            Text(c.name.isEmpty ? c.host : c.name).foregroundStyle(.secondary)
                            Spacer()
                            if model.address == c.ip { Image(systemName: "checkmark").foregroundStyle(Color.accentOrange) }
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                }
            }
            .padding(12)
            .background(RoundedRectangle(cornerRadius: 10).fill(Color.secondary.opacity(0.07)))
        } else if model.searched && !model.finding {
            Text("No MPC announced itself on this Mac's networks. Is it on, and on the same network? If macOS asked whether Live Remote may find devices on your local network, choose Allow and search again. Or type its address (on the MPC: Menu > Preferences > Network).")
                .font(.callout).foregroundStyle(.secondary)
        }
        Text("The first time, macOS asks whether Live Remote may find devices on your local network: choose Allow. It asks once; updates keep the answer.")
            .font(.callout).foregroundStyle(.secondary)
        HStack {
            Button("Install on the MPC") { Task { _ = await model.runStep(["install", "mpc"], thenMPC: true) } }
                .controlSize(.large).buttonStyle(.borderedProminent)
                .disabled(model.running || model.loadAddress() == nil || !model.isInstalledCopy)
            Button("Check") { Task { await model.refresh(mpc: true) } }.disabled(model.running || model.checking)
            Spacer()
            Button("Restart the MPC app…") { confirmRestart = true }.disabled(model.running || model.loadAddress() == nil)
        }
        .alert("Restart the MPC app?", isPresented: $confirmRestart) {
            Button("Restart") { Task { _ = await model.runStep(["mpc", "restart-app"], thenMPC: true) } }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The MPC lists a newly installed plugin after its app starts again. Unsaved work on the MPC is lost.")
        }
        ProgressList()
        GroupCard(group: model.group("mpc"), title: "MPC")
    }
}

struct LivePage: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        PageHeader(title: "Ableton Live", text: "Live loads the LiveRemote script as a Control Surface. The stock Push2 surface runs alongside, invisible, for the device pages and Live's device pictures; it uses Live Remote's own MIDI ports, so no IAC bus is needed.")
        StepsBox(text: """
        In Live: Settings > Link, Tempo & MIDI.
        Control Surface:
          1. In an empty row choose LiveRemote. Input: None. Output: None.
          2. In another empty row choose Push2. Input: Live Remote Devices. Output: Live Remote Devices.
        MIDI Ports: for the input "Live Remote", switch Track on (the pads).
        Link: switch Link Audio on (audio from Live on the MPC).
        If Live was open while Live Remote was installed, quit and reopen it first.
        """)
        Text("This page checks again every few seconds. It reads what Live writes to its log at its start, and its saved settings: after a change in Live's settings, quitting and reopening Live makes the checks certain.")
            .font(.callout).foregroundStyle(.secondary)
        GroupCard(group: model.group("live"))
    }
}

struct PermissionsPage: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        PageHeader(title: "Permissions", text: "macOS asks once whether a program may use your local network. Live needs it for Link and audio; Live Remote for the MPC. Nothing else is needed: no access to files, the screen or other apps.")
        GroupCard(group: model.group("permissions"))
    }
}

struct StatusPage: View {
    @EnvironmentObject var model: SetupModel
    var body: some View {
        HStack(alignment: .top) {
            PageHeader(title: "Status", text: "Every part of Live Remote, checked now.")
            Spacer()
            Button("Check again") { Task { await model.refresh(mpc: true) } }.disabled(model.checking || model.running)
        }
        ProgressList()
        if let r = model.report {
            ForEach(r.groups.filter { $0.id != "mpc" }) { g in GroupCard(group: g) }
            GroupCard(group: model.mpcReport, title: "MPC")
        } else {
            GroupCard(group: nil, title: "Checking")
        }
    }
}

struct UninstallSheet: View {
    @EnvironmentObject var model: SetupModel
    @Environment(\.dismiss) private var dismiss
    @State private var fromMPC = true
    @State private var purge = false
    @State private var sshChoice: String? = nil
    /// the MPC lets only keys in, this Mac's among them: what happens to SSH is the user's choice
    private var keyOnly: Bool { model.ssh.map { $0.isKeyOnly && $0.ours } ?? false }
    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Uninstall Live Remote").font(.title2.weight(.semibold))
            if model.uninstalled {
                Text("Live Remote is removed. Live's Control Surface rows for LiveRemote and Push2 stay as they are until you change them.")
                    .foregroundStyle(.secondary)
                ProgressList()
                HStack { Spacer(); Button("Quit") { NSApp.terminate(nil) }.keyboardShortcut(.defaultAction) }
            } else {
                Text("Removes the helper, the LiveRemote script and this app. Your Live Sets and Live's settings are not changed.")
                    .foregroundStyle(.secondary)
                Toggle("Also remove Live Remote and its launcher plugin from the MPC", isOn: $fromMPC)
                Toggle("Also remove the settings and this Mac's key for the MPC", isOn: $purge)
                if model.sshLoading {
                    HStack { ProgressView().controlSize(.small); Text("Reading the MPC's SSH settings…").foregroundStyle(.secondary) }
                } else if keyOnly && fromMPC {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("SSH on the MPC lets only keys in, and this Mac's Live Remote key is one of them. After uninstalling:")
                            .fixedSize(horizontal: false, vertical: true)
                        Picker("", selection: $sshChoice) {
                            Text("Keep the Live Remote key: it stays on the MPC and on this Mac, so you can still get in with it").tag(String?.some("keep"))
                            Text("Open SSH again: anyone on your network can log in, as in developer mode's default; the key goes").tag(String?.some("open"))
                        }
                        .pickerStyle(.radioGroup).labelsHidden()
                    }
                    .padding(12)
                    .background(RoundedRectangle(cornerRadius: 8).fill(Color.secondary.opacity(0.08)))
                } else if keyOnly && purge {
                    Text("This Mac's Live Remote key stays: SSH on the MPC lets only keys in, and this key is one of them.")
                        .font(.callout).foregroundStyle(.secondary)
                }
                ProgressList()
                HStack {
                    Spacer()
                    Button("Cancel") { dismiss() }.keyboardShortcut(.cancelAction).disabled(model.running)
                    Button("Uninstall", role: .destructive) {
                        Task { await model.uninstall(mpc: fromMPC, purge: purge, ssh: keyOnly && fromMPC ? sshChoice : nil) }
                    }
                    .disabled(model.running || model.sshLoading || (keyOnly && fromMPC && sshChoice == nil))
                }
            }
        }
        .padding(24)
        .frame(width: 560)
        .task { if model.loadAddress() != nil { await model.loadSSH() } }
    }
}

/// the MPC's SSH access: key-only or open, the user's own key, and "Use in Terminal"
struct SSHSheet: View {
    @EnvironmentObject var model: SetupModel
    @Environment(\.dismiss) private var dismiss
    @State private var keyChoice = ""       // "" none, "paste", or a file in ~/.ssh
    @State private var pasted = ""
    @State private var hostName = ""
    @State private var confirmLeave = false
    @State private var confirmOpen = false
    @State private var confirmTerminal = false
    private let keyFiles = SetupModel.publicKeyFiles()

    private var chosenKey: String? { SetupModel.keyFile(choice: keyChoice, pasted: pasted) }
    /// a pasted key starts with its type (lrsetup checks it in full)
    private var keyReady: Bool {
        let t = pasted.trimmingCharacters(in: .whitespacesAndNewlines)
        return keyChoice != "paste" || ["ssh-", "ecdsa-", "sk-"].contains { t.hasPrefix($0) }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("SSH access to the MPC").font(.title2.weight(.semibold))
            if let a = model.ssh {
                current(a)
                if a.isOpen { lockChoice(a) } else if a.isKeyOnly { keyOnlyChoices(a) }
                terminal(a)
                Text("If you ever lose access: on the MPC switch Developer Panel off and on again (Menu > Preferences > Enhancements). SSH is then open again, with no keys, and pairing in Live Remote adds this Mac's key again.")
                    .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            } else if model.sshLoading {
                HStack { ProgressView().controlSize(.small); Text("Reading the MPC's SSH settings…").foregroundStyle(.secondary) }
            } else {
                Text("The MPC did not answer. Check that it is on and its Developer Panel is on, then try again.").foregroundStyle(.secondary)
            }
            ProgressList()
            HStack {
                Spacer()
                Button("Done") { dismiss() }.keyboardShortcut(.defaultAction).disabled(model.running)
            }
        }
        .padding(24)
        .frame(width: 620)
        .onChange(of: model.ssh?.suggest) { _, s in if hostName.isEmpty, let s { hostName = s } }
        .onAppear { if let s = model.ssh?.suggest { hostName = s } }
        .alert("Leave SSH open?", isPresented: $confirmLeave) {
            Button("Leave Open", role: .destructive) { Task { await model.sshStep(["open"]) } }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Anyone on your network can log in to the MPC as root, with no password and no key, and change or delete anything on it. Status keeps showing this as a warning.")
        }
        .alert("Open SSH again?", isPresented: $confirmOpen) {
            Button("Open Again", role: .destructive) { Task { await model.sshStep(["open"]) } }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Developer mode's setting comes back: anyone on your network can log in to the MPC as root, with no password and no key. The keys on the MPC stay.")
        }
        .alert("Add the MPC to ~/.ssh/config?", isPresented: $confirmTerminal) {
            Button("Add") { Task { await model.sshStep(["terminal", hostName]) } }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Live Remote adds this entry, and removes it again when it is uninstalled with its settings:\n\nHost \(hostName)\n    HostName \(model.ssh?.address ?? "")\n    User root\n    IdentityFile \"\(model.ssh?.key_file ?? "")\"\n    IdentitiesOnly yes")
        }
    }

    @ViewBuilder private func current(_ a: SSHAccess) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 12) {
            StateIcon(state: a.isOpen ? .warn : a.isKeyOnly ? .ok : .info)
            VStack(alignment: .leading, spacing: 4) {
                if a.isOpen {
                    Text("Open to everyone on your network").font(.headline)
                    Text("Anyone on your network can log in to the MPC as root, with no password and no key. Developer mode starts the MPC this way.")
                        .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                } else if a.isKeyOnly {
                    Text("Key-only").font(.headline)
                    Text("Only these keys get in:").foregroundStyle(.secondary)
                } else {
                    Text("A setting of its own").font(.headline)
                    Text("The MPC's SSH is set up neither as developer mode's open default nor key-only. Live Remote leaves it as it is.")
                        .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                if !a.keys.isEmpty {
                    if a.isOpen { Text("Keys on the MPC:").foregroundStyle(.secondary).padding(.top, 4) }
                    ForEach(Array(a.keys.enumerated()), id: \.offset) { _, k in
                        Label(k.ours ? k.name + " (this Mac)" : k.name, systemImage: "key").font(.callout)
                    }
                }
            }
        }
    }

    @ViewBuilder private func keyPicker(_ title: String) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(title)
                Picker(selection: $keyChoice) {
                    Text("None").tag("")
                    ForEach(keyFiles, id: \.self) { f in Text((f as NSString).abbreviatingWithTildeInPath).tag(f) }
                    Text("Paste a public key…").tag("paste")
                } label: { EmptyView() }
                .labelsHidden().fixedSize()
            }
            if keyChoice == "paste" {
                TextEditor(text: $pasted)
                    .font(.system(.caption, design: .monospaced))
                    .frame(height: 54)
                    .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.secondary.opacity(0.3)))
            }
        }
    }

    @ViewBuilder private func lockChoice(_ a: SSHAccess) -> some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Key-only (recommended)").font(.headline)
            Text("Only the keys on the MPC get in: this Mac's Live Remote key, and your own if you choose it here. Live Remote then checks with a fresh connection, and undoes the lock by itself if this Mac's key does not get in.")
                .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            keyPicker("Your key:")
            Button("Allow Keys Only") {
                var args = ["lock"]
                if let k = chosenKey { args += ["--key", k] }
                Task { await model.sshStep(args) }
            }
            .buttonStyle(.borderedProminent).disabled(model.running || !keyReady)
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 10).fill(Color.secondary.opacity(0.07)))
        HStack(alignment: .firstTextBaseline) {
            VStack(alignment: .leading, spacing: 4) {
                Text("Leave open").font(.headline)
                Text(a.left_open ? "You chose to leave it open. Status keeps showing the warning." : "Status keeps showing a warning.")
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Button("Leave Open…") { confirmLeave = true }.disabled(model.running || a.left_open)
        }
        .padding(.horizontal, 14)
    }

    @ViewBuilder private func keyOnlyChoices(_ a: SSHAccess) -> some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Add your own key").font(.headline)
            keyPicker("Key:")
            Button("Add Key") {
                if let k = chosenKey { Task { await model.sshStep(["add-key", k]) } }
            }
            .disabled(model.running || keyChoice.isEmpty || !keyReady)
        }
        .padding(14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 10).fill(Color.secondary.opacity(0.07)))
        HStack(alignment: .firstTextBaseline) {
            VStack(alignment: .leading, spacing: 4) {
                Text("Open again").font(.headline)
                Text("Developer mode's default: anyone on your network gets in.").foregroundStyle(.secondary)
            }
            Spacer()
            Button("Open SSH Again…") { confirmOpen = true }.disabled(model.running)
        }
        .padding(.horizontal, 14)
    }

    @ViewBuilder private func terminal(_ a: SSHAccess) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Use in Terminal").font(.headline)
            if let h = a.host {
                Text("In Terminal: ssh \(h)").font(.system(.body, design: .monospaced)).textSelection(.enabled)
            } else {
                Text("Adds a Host to ~/.ssh/config with this Mac's Live Remote key, so that ssh and the tools using it reach the MPC by a name. Entries already there stay as they are.")
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                HStack {
                    TextField("Name", text: $hostName).textFieldStyle(.roundedBorder).frame(width: 180)
                    Button("Add to ~/.ssh/config…") { confirmTerminal = true }.disabled(model.running || hostName.isEmpty)
                }
            }
        }
    }
}
