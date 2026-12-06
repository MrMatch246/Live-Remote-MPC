// Renders the app icon (AppIcon.icns): the MPC's 4 x 4 pads on a dark tile, some lit in Live Remote's orange.
// Usage: swift make_icon.swift <out.icns>   (install/build.sh runs it when the icon is missing)
import AppKit
import CoreGraphics

let out = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "AppIcon.icns"
let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("LiveRemote.iconset")
try? FileManager.default.removeItem(at: tmp)
try! FileManager.default.createDirectory(at: tmp, withIntermediateDirectories: true)

func render(_ px: Int) -> Data {
    let s = CGFloat(px)
    let cs = CGColorSpaceCreateDeviceRGB()
    let cx = CGContext(data: nil, width: px, height: px, bitsPerComponent: 8, bytesPerRow: 0, space: cs,
                       bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    // the tile: macOS's icon grid (824 of 1024, centred), continuous corners
    let inset = s * 100 / 1024, side = s - 2 * inset, r = side * 0.225
    let tile = CGPath(roundedRect: CGRect(x: inset, y: inset, width: side, height: side), cornerWidth: r, cornerHeight: r, transform: nil)
    cx.saveGState()
    cx.setShadow(offset: CGSize(width: 0, height: -s * 0.012), blur: s * 0.03, color: CGColor(gray: 0, alpha: 0.45))
    cx.addPath(tile); cx.setFillColor(CGColor(red: 0.12, green: 0.12, blue: 0.125, alpha: 1)); cx.fillPath()
    cx.restoreGState()
    cx.saveGState()
    cx.addPath(tile); cx.clip()
    let grad = CGGradient(colorsSpace: cs, colors: [CGColor(red: 0.20, green: 0.20, blue: 0.21, alpha: 1),
                                                    CGColor(red: 0.09, green: 0.09, blue: 0.095, alpha: 1)] as CFArray, locations: [0, 1])!
    cx.drawLinearGradient(grad, start: CGPoint(x: 0, y: inset + side), end: CGPoint(x: 0, y: inset), options: [])
    // the pads
    let margin = side * 0.17, gap = side * 0.045
    let pad = (side - 2 * margin - 3 * gap) / 4
    let lit: Set<Int> = [12, 9, 6, 3, 13, 10, 7]   // row-major from the top left: a rising line, Live's orange
    for row in 0..<4 {
        for col in 0..<4 {
            let i = row * 4 + col
            let x = inset + margin + CGFloat(col) * (pad + gap)
            let y = inset + side - margin - CGFloat(row + 1) * pad - CGFloat(row) * gap
            let p = CGPath(roundedRect: CGRect(x: x, y: y, width: pad, height: pad), cornerWidth: pad * 0.16, cornerHeight: pad * 0.16, transform: nil)
            if lit.contains(i) {
                let strong = [12, 9, 6, 3].contains(i)
                cx.saveGState()
                cx.setShadow(offset: .zero, blur: pad * 0.35, color: CGColor(red: 1, green: 0.69, blue: 0.23, alpha: strong ? 0.75 : 0.35))
                cx.addPath(p)
                cx.setFillColor(strong ? CGColor(red: 1, green: 0.69, blue: 0.23, alpha: 1) : CGColor(red: 0.55, green: 0.38, blue: 0.14, alpha: 1))
                cx.fillPath()
                cx.restoreGState()
            } else {
                cx.addPath(p); cx.setFillColor(CGColor(red: 0.26, green: 0.26, blue: 0.27, alpha: 1)); cx.fillPath()
            }
        }
    }
    cx.restoreGState()
    let rep = NSBitmapImageRep(cgImage: cx.makeImage()!)
    return rep.representation(using: .png, properties: [:])!
}

for base in [16, 32, 128, 256, 512] {
    try! render(base).write(to: tmp.appendingPathComponent("icon_\(base)x\(base).png"))
    try! render(base * 2).write(to: tmp.appendingPathComponent("icon_\(base)x\(base)@2x.png"))
}
let p = Process()
p.executableURL = URL(fileURLWithPath: "/usr/bin/iconutil")
p.arguments = ["-c", "icns", tmp.path, "-o", out]
try! p.run(); p.waitUntilExit()
exit(p.terminationStatus)
