import AppKit

enum AppIcon {
    /// Blue rounded tile with a dashed selection and scissors, like the Cutefish icon.
    static func image(size: CGFloat) -> NSImage {
        NSImage(size: NSSize(width: size, height: size), flipped: false) { r in
            let s = r.width / 1024
            let tile = NSRect(x: 100 * s, y: 100 * s, width: 824 * s, height: 824 * s)
            let shape = NSBezierPath(roundedRect: tile, xRadius: 185 * s, yRadius: 185 * s)
            NSGradient(starting: NSColor(srgbRed: 0.30, green: 0.62, blue: 1.0, alpha: 1),
                       ending: NSColor(srgbRed: 0.03, green: 0.38, blue: 0.88, alpha: 1))?.draw(in: shape, angle: -90)
            let sel = NSBezierPath(roundedRect: tile.insetBy(dx: 160 * s, dy: 190 * s), xRadius: 30 * s, yRadius: 30 * s)
            sel.lineWidth = 34 * s
            sel.lineCapStyle = .round
            let dash: [CGFloat] = [70 * s, 48 * s]
            sel.setLineDash(dash, count: 2, phase: 0)
            NSColor.white.setStroke()
            sel.stroke()
            let config = NSImage.SymbolConfiguration(pointSize: 330 * s, weight: .bold)
                .applying(.init(paletteColors: [NSColor(srgbRed: 1, green: 0.84, blue: 0.20, alpha: 1)]))
            if let sc = NSImage(systemSymbolName: "scissors", accessibilityDescription: nil)?.withSymbolConfiguration(config) {
                let sz = sc.size
                sc.draw(in: NSRect(x: tile.maxX - sz.width - 70 * s, y: tile.minY + 70 * s, width: sz.width, height: sz.height))
            }
            return true
        }
    }

    static func writeIconset(to dir: URL) {
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        for base in [16, 32, 128, 256, 512] {
            for scale in [1, 2] {
                let px = base * scale
                guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px,
                                                 bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false,
                                                 colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { continue }
                rep.size = NSSize(width: px, height: px)
                NSGraphicsContext.saveGraphicsState()
                NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
                image(size: CGFloat(px)).draw(in: NSRect(x: 0, y: 0, width: px, height: px))
                NSGraphicsContext.restoreGraphicsState()
                let name = scale == 1 ? "icon_\(base)x\(base).png" : "icon_\(base)x\(base)@2x.png"
                try? rep.representation(using: .png, properties: [:])?.write(to: dir.appendingPathComponent(name))
            }
        }
    }
}
