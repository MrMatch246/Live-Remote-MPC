// The bridge to lrsetup (install/core): runs it with --json, decodes its reports and its progress lines.
import Foundation

enum CheckState: String, Codable {
    case ok, info, wait, warn, fail, unknown
}

struct FixAction: Codable, Hashable {
    var id: String
    var label: String
    var args: String?
    var url: String?
    var steps: String?
}

struct Check: Codable, Identifiable, Hashable {
    var id: String
    var title: String
    var state: CheckState
    var detail: String
    var fix: FixAction?
}

struct CheckGroup: Codable, Identifiable, Hashable {
    var id: String
    var title: String
    var checks: [Check]
}

struct Report: Codable {
    var version: String
    var groups: [CheckGroup]
    var summary: CheckState
    func group(_ id: String) -> CheckGroup? { groups.first { $0.id == id } }
}

struct ProgressLine: Codable, Identifiable, Hashable {
    var step: String
    var state: CheckState
    var detail: String
    var id: String { step + ":" + detail }
}

struct Candidate: Codable, Identifiable, Hashable {
    var ip: String
    var name: String
    var host: String
    var is_mpc: Bool
    var paired: Bool
    var detail: String
    var id: String { ip }
}

/// one line of the MPC's authorized_keys
struct SSHKey: Codable, Hashable {
    var type: String
    var comment: String
    var ours: Bool
    var name: String { comment.isEmpty ? "A key without a name (\(type))" : comment }
}

/// the MPC's SSH access (lrsetup mpc ssh status)
struct SSHAccess: Codable {
    var mode: String            // "open", "key-only", "unknown"
    var keys: [SSHKey]
    var ours: Bool              // this Mac's Live Remote key is on the MPC
    var orig: Bool
    var left_open: Bool         // the user chose to leave it open
    var host: String?           // the ~/.ssh/config Host using this Mac's key
    var suggest: String         // a free Host name
    var key_file: String
    var address: String
    var isOpen: Bool { mode == "open" }
    var isKeyOnly: Bool { mode == "key-only" }
}

final class Engine: @unchecked Sendable {
    static let shared = Engine()

    /// lrsetup beside this app's executable; in development (swift run) LR_SETUP / LR_PAYLOAD point elsewhere
    let tool: URL = {
        if let p = ProcessInfo.processInfo.environment["LR_SETUP"] { return URL(fileURLWithPath: p) }
        return Bundle.main.bundleURL.appendingPathComponent("Contents/MacOS/lrsetup")
    }()

    private func baseArgs() -> [String] {
        var a = ["--json"]
        if let p = ProcessInfo.processInfo.environment["LR_PAYLOAD"] { a += ["--payload", p] }
        return a
    }

    /// a process's output, collected on its pipe's thread
    private final class Collector: @unchecked Sendable {
        private let lock = NSLock()
        private var data = Data()
        func append(_ d: Data) { lock.lock(); data.append(d); lock.unlock() }
        /// complete lines (without the newline) taken out; the rest stays (all of it when final)
        func lines(final: Bool) -> [Data] {
            lock.lock(); defer { lock.unlock() }
            var out: [Data] = []
            while let nl = data.firstIndex(of: 10) {
                out.append(Data(data[data.startIndex..<nl]))
                data.removeSubrange(data.startIndex...nl)
            }
            if final, !data.isEmpty { out.append(data); data = Data() }
            return out
        }
        var all: Data { lock.lock(); defer { lock.unlock() }; return data }
    }

    private func launch(_ args: [String], onChunk: (@Sendable (Collector) -> Void)?, done: @escaping @Sendable (Int32, Collector) -> Void) {
        let p = Process()
        p.executableURL = tool
        p.arguments = args + baseArgs()
        let out = Pipe()
        p.standardOutput = out
        p.standardError = FileHandle.nullDevice
        let c = Collector()
        out.fileHandleForReading.readabilityHandler = { h in
            let d = h.availableData
            if d.isEmpty { return }
            c.append(d)
            onChunk?(c)
        }
        p.terminationHandler = { proc in
            out.fileHandleForReading.readabilityHandler = nil
            c.append(out.fileHandleForReading.readDataToEndOfFile())
            done(proc.terminationStatus, c)
        }
        do { try p.run() } catch { done(-1, c) }
    }

    /// run to the end, collecting stdout
    func run(_ args: [String]) async -> (Int32, Data) {
        await withCheckedContinuation { cont in
            launch(args, onChunk: nil) { status, c in cont.resume(returning: (status, c.all)) }
        }
    }

    /// run a step, handing each progress line over as it comes
    func step(_ args: [String], onLine: @escaping @MainActor @Sendable (ProgressLine) -> Void) async -> Bool {
        await withCheckedContinuation { cont in
            @Sendable func deliver(_ lines: [Data]) {
                for l in lines {
                    if let pl = try? JSONDecoder().decode(ProgressLine.self, from: l) { Task { @MainActor in onLine(pl) } }
                }
            }
            launch(args, onChunk: { c in deliver(c.lines(final: false)) }) { status, c in
                deliver(c.lines(final: true))
                cont.resume(returning: status == 0)
            }
        }
    }

    func status(mpc: Bool) async -> Report? {
        #if LR_DEV
        if Demo.on { return Demo.report }
        #endif
        let (_, d) = await run(mpc ? ["status"] : ["status", "--no-mpc"])
        return try? JSONDecoder().decode(Report.self, from: d)
    }

    func sshStatus() async -> SSHAccess? {
        #if LR_DEV
        if Demo.on { return Demo.ssh }
        #endif
        let (_, d) = await run(["mpc", "ssh", "status"])
        return try? JSONDecoder().decode(SSHAccess.self, from: d)
    }

    func findMPCs() async -> [Candidate] {
        #if LR_DEV
        if Demo.on { return [] }
        #endif
        let (_, d) = await run(["mpc", "find"])
        return (try? JSONDecoder().decode([Candidate].self, from: d)) ?? []
    }

    func version() async -> String {
        #if LR_DEV
        if Demo.on { return Demo.version }
        #endif
        let p = Process()
        p.executableURL = tool
        p.arguments = ["version"] + Array(baseArgs().dropFirst())
        let out = Pipe()
        p.standardOutput = out
        try? p.run()
        p.waitUntilExit()
        return String(data: out.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8)?
            .trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
    }
}
