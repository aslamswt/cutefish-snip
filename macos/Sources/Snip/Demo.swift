import AppKit

/// `Snip --demo DIR` drives the real editor and capture overlay with a fictional
/// sample image and writes screenshots to DIR (used in CI and for the README).
@MainActor
enum Demo {
    static var outputDir: URL?

    static func run(app: AppDelegate, dir: URL) async {
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        NSApp.appearance = NSAppearance(named: .aqua)
        app.showEditor()
        guard let editor = app.editor, let window = editor.window else { return finish("no editor window") }
        window.setFrame(NSRect(x: 60, y: 60, width: 1180, height: 780), display: true)
        await pause(1.2)
        snapshot(window, dir.appendingPathComponent("mac-start.png"))

        let sample = makeSample()
        editor.setImage(sample, savedURL: nil)
        await pause(0.6)
        if let c = editor.canvas {
            c.tool = .pen
            c.push(Doc(marks: sampleMarks(), crop: CGRect(origin: .zero, size: sample.size)))
        }
        await pause(1.0)
        snapshot(window, dir.appendingPathComponent("mac-editor-light.png"))

        NSApp.appearance = NSAppearance(named: .darkAqua)
        await pause(1.0)
        snapshot(window, dir.appendingPathComponent("mac-editor-dark.png"))
        NSApp.appearance = NSAppearance(named: .aqua)

        if let c = editor.canvas {
            c.tool = .crop
            c.setCropDraft(CGRect(x: 230, y: 70, width: 960, height: 670))
            await pause(1.0)
            snapshot(window, dir.appendingPathComponent("mac-crop.png"))
            c.cancelCrop()
            if let img = c.rendered(), let data = encodeImage(img, as: .png) {
                try? data.write(to: dir.appendingPathComponent("mac-result.png"))
            }
        }

        // Capture overlay over a fictional desktop, in a normal window so it can be photographed.
        let desktop = makeDesktop(size: CGSize(width: 2880, height: 1800), sample: sample)
        let session = CaptureSession(mode: .rect) { _ in }
        let frame = NSRect(x: 0, y: 0, width: 1440, height: 900)
        let ow = NSWindow(contentRect: frame, styleMask: .borderless, backing: .buffered, defer: false)
        ow.isReleasedWhenClosed = false
        let screen = NSScreen.main ?? NSScreen.screens[0]
        let overlay = OverlayView(frame: frame, image: desktop, screen: screen, session: session)
        ow.contentView = overlay
        overlay.addBar()
        overlay.demoSelect(CGRect(x: 560, y: 300, width: 520, height: 340))
        ow.orderFrontRegardless()
        await pause(1.0)
        snapshot(ow, dir.appendingPathComponent("mac-capture.png"))
        ow.orderOut(nil)

        print("SNIP-DEMO windows visible to Window mode: \(CaptureSession.listWindows().count)")
        finish(nil)
    }

    private static func pause(_ seconds: Double) async {
        try? await Task.sleep(for: .seconds(seconds))
    }

    private static func finish(_ error: String?) {
        if let error { print("SNIP-DEMO FAILED: \(error)") } else { print("SNIP-DEMO OK") }
        NSApp.terminate(nil)
    }

    /// Photographs a whole window (title bar and toolbar included) without needing screen-recording access.
    private static func snapshot(_ window: NSWindow, _ url: URL) {
        guard let frameView = window.contentView?.superview ?? window.contentView else { return }
        frameView.layoutSubtreeIfNeeded()
        frameView.displayIfNeeded()
        guard let rep = frameView.bitmapImageRepForCachingDisplay(in: frameView.bounds) else { return }
        frameView.cacheDisplay(in: frameView.bounds, to: rep)
        try? rep.representation(using: .png, properties: [:])?.write(to: url)
        print("SNIP-DEMO wrote \(url.lastPathComponent) \(rep.pixelsWide)x\(rep.pixelsHigh)")

        // Also try the real composited window, which includes vibrancy; this needs permission and may fail.
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/usr/sbin/screencapture")
        let alt = url.deletingPathExtension().appendingPathExtension("window.png")
        p.arguments = ["-x", "-o", "-l", "\(window.windowNumber)", alt.path]
        try? p.run()
        p.waitUntilExit()
    }

    // MARK: fictional content

    private static func text(_ s: String, _ x: CGFloat, _ y: CGFloat, _ size: CGFloat,
                             _ weight: NSFont.Weight = .regular, _ color: NSColor = NSColor(white: 0.1, alpha: 1)) {
        (s as NSString).draw(at: CGPoint(x: x, y: y), withAttributes: [
            .font: NSFont.systemFont(ofSize: size, weight: weight), .foregroundColor: color,
        ])
    }

    private static func card(_ r: CGRect) {
        let p = NSBezierPath(roundedRect: r, xRadius: 14, yRadius: 14)
        NSColor.white.setFill()
        p.fill()
        NSColor.black.withAlphaComponent(0.07).setStroke()
        p.stroke()
    }

    private static func render(_ size: CGSize, _ draw: @escaping (CGRect) -> Void) -> CGImage {
        let img = NSImage(size: size, flipped: true) { r in draw(r); return true }
        var rect = CGRect(origin: .zero, size: size)
        return img.cgImage(forProposedRect: &rect, context: nil, hints: [.ctm: AffineTransform.identity])!
    }

    /// "Northwind Analytics", a made-up dashboard with example.com addresses.
    static func makeSample() -> CGImage {
        let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: 1200, pixelsHigh: 760, bitsPerSample: 8,
                                   samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB,
                                   bytesPerRow: 0, bitsPerPixel: 0)!
        rep.size = NSSize(width: 1200, height: 760)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
        let ctx = NSGraphicsContext.current!.cgContext
        ctx.translateBy(x: 0, y: 760)
        ctx.scaleBy(x: 1, y: -1)
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
        drawSample()
        NSGraphicsContext.restoreGraphicsState()
        return rep.cgImage!
    }

    private static func drawSample() {
        let indigo = NSColor(srgbRed: 0.31, green: 0.27, blue: 0.90, alpha: 1)
        let grey = NSColor(srgbRed: 0.45, green: 0.45, blue: 0.50, alpha: 1)
        NSColor(srgbRed: 0.96, green: 0.965, blue: 0.975, alpha: 1).setFill()
        CGRect(x: 0, y: 0, width: 1200, height: 760).fill()
        NSColor.white.setFill()
        CGRect(x: 0, y: 0, width: 1200, height: 60).fill()
        indigo.setFill()
        NSBezierPath(ovalIn: CGRect(x: 20, y: 16, width: 28, height: 28)).fill()
        text("Northwind Analytics", 58, 19, 17, .bold)
        text("Q3 2026 · Report", 1010, 21, 13, .regular, grey)
        NSColor.white.setFill()
        CGRect(x: 0, y: 60, width: 210, height: 700).fill()
        for (i, item) in ["Overview", "Revenue", "Customers", "Products", "Campaigns", "Settings"].enumerated() {
            if i == 0 {
                NSColor(srgbRed: 0.93, green: 0.93, blue: 1, alpha: 1).setFill()
                NSBezierPath(roundedRect: CGRect(x: 14, y: 84, width: 182, height: 36), xRadius: 9, yRadius: 9).fill()
            }
            text(item, 34, 92 + CGFloat(i) * 46, 14, i == 0 ? .semibold : .regular, i == 0 ? indigo : grey)
        }
        let labels = ["Revenue", "New customers", "Churn"], values = ["$1.24M", "3,482", "2.1%"], deltas = ["+24%", "+12%", "−0.4%"]
        for i in 0..<3 {
            let x = 240 + CGFloat(i) * 312
            card(CGRect(x: x, y: 88, width: 288, height: 128))
            text(labels[i], x + 22, 106, 14, .regular, grey)
            text(values[i], x + 22, 128, 34, .bold)
            NSColor(srgbRed: 0.88, green: 0.97, blue: 0.90, alpha: 1).setFill()
            NSBezierPath(roundedRect: CGRect(x: x + 200, y: 146, width: 64, height: 26), xRadius: 13, yRadius: 13).fill()
            text(deltas[i], x + 212, 150, 13, .semibold, NSColor(srgbRed: 0.1, green: 0.55, blue: 0.25, alpha: 1))
        }
        card(CGRect(x: 240, y: 240, width: 600, height: 490))
        text("Monthly revenue", 262, 260, 16, .semibold)
        text("Thousands of USD", 262, 284, 12, .regular, grey)
        let months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep"]
        let values2: [CGFloat] = [82, 95, 90, 118, 126, 141, 152, 168, 205]
        for i in 0..<9 {
            let h = values2[i] * 1.7, x = 276 + CGFloat(i) * 62
            (i == 8 ? indigo : NSColor(srgbRed: 0.75, green: 0.74, blue: 0.98, alpha: 1)).setFill()
            NSBezierPath(roundedRect: CGRect(x: x, y: 690 - h, width: 38, height: h), xRadius: 7, yRadius: 7).fill()
            text(months[i], x + 7, 698, 11, .regular, grey)
        }
        card(CGRect(x: 864, y: 240, width: 312, height: 490))
        text("Recent orders", 886, 260, 16, .semibold)
        let names = ["Alex Morgan", "Priya Shah", "Tom Becker", "Lena Ortiz", "Sam Lee", "Noah Kim"]
        let amounts = ["$1,280", "$940", "$2,315", "$610", "$1,795", "$480"]
        for i in 0..<6 {
            let y = 304 + CGFloat(i) * 70
            NSColor(srgbRed: 0.85 - CGFloat(i) * 0.05, green: 0.88, blue: 0.98 - CGFloat(i) * 0.04, alpha: 1).setFill()
            NSBezierPath(ovalIn: CGRect(x: 888, y: y + 2, width: 32, height: 32)).fill()
            text(names[i], 930, y, 14, .semibold)
            let mail = names[i].lowercased().replacingOccurrences(of: " ", with: ".") + "@example.com"
            text(mail, 930, y + 20, 11, .regular, grey)
            text(amounts[i], 1110, y + 8, 14, .semibold)
        }
    }

    static func sampleMarks() -> [Mark] {
        let red = Palette.colors[2], yellow = Palette.colors[4], blue = Palette.colors[6], green = Palette.colors[5]
        var squiggle: [CGPoint] = []
        for i in 0...30 { squiggle.append(CGPoint(x: 856 + CGFloat(i) * 3.2, y: 186 + 6 * sin(CGFloat(i) / 3))) }
        return [
            Mark(kind: .highlighter, points: [CGPoint(x: 262, y: 150), CGPoint(x: 392, y: 150)], color: yellow, width: 34),
            Mark(kind: .pixelate, points: [CGPoint(x: 926, y: 318), CGPoint(x: 1100, y: 720)], color: red, width: 10),
            Mark(kind: .rect, points: [CGPoint(x: 752, y: 326), CGPoint(x: 826, y: 712)], color: red, width: 5),
            Mark(kind: .arrow, points: [CGPoint(x: 640, y: 336), CGPoint(x: 744, y: 372)], color: red, width: 5),
            Mark(kind: .text, points: [CGPoint(x: 440, y: 318)], color: red, width: 30, text: "Best month yet!"),
            Mark(kind: .ellipse, points: [CGPoint(x: 538, y: 130), CGPoint(x: 676, y: 196)], color: blue, width: 4),
            Mark(kind: .pen, points: squiggle, color: green, width: 5),
        ]
    }

    /// A plain gradient desktop with the sample shown as a window.
    static func makeDesktop(size: CGSize, sample: CGImage) -> CGImage {
        render(size) { r in
            NSGradient(colors: [NSColor(srgbRed: 0.13, green: 0.20, blue: 0.52, alpha: 1),
                                NSColor(srgbRed: 0.36, green: 0.25, blue: 0.66, alpha: 1),
                                NSColor(srgbRed: 0.93, green: 0.47, blue: 0.55, alpha: 1)])?.draw(in: r, angle: -35)
            let s = size.width / 1440
            let win = CGRect(x: 120 * s, y: 110 * s, width: 1000 * s, height: 633 * s + 28 * s)
            NSGraphicsContext.current?.cgContext.setShadow(offset: CGSize(width: 0, height: -20 * s), blur: 60 * s,
                                                           color: NSColor.black.withAlphaComponent(0.4).cgColor)
            NSColor(white: 0.97, alpha: 1).setFill()
            NSBezierPath(roundedRect: win, xRadius: 12 * s, yRadius: 12 * s).fill()
            NSGraphicsContext.current?.cgContext.setShadow(offset: .zero, blur: 0, color: nil)
            for (i, c) in [NSColor.systemRed, .systemYellow, .systemGreen].enumerated() {
                c.setFill()
                NSBezierPath(ovalIn: CGRect(x: win.minX + (14 + CGFloat(i) * 20) * s, y: win.minY + 8 * s,
                                            width: 12 * s, height: 12 * s)).fill()
            }
            NSImage(cgImage: sample, size: .zero).draw(in: CGRect(x: win.minX, y: win.minY + 28 * s,
                                                                  width: win.width, height: 633 * s),
                                                       from: .zero, operation: .sourceOver, fraction: 1,
                                                       respectFlipped: true, hints: nil)
        }
    }
}
