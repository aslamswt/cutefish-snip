import AppKit
import ScreenCaptureKit

/// An on-screen window, in global coordinates with a top-left origin (Core Graphics space).
struct ScreenWindow {
    let frame: CGRect
    let title: String
}

/// One snip: freezes every screen, lets the user pick an area, window, shape or screen,
/// and hands back the pixels (or nil when cancelled).
@MainActor
final class CaptureSession {
    private(set) var mode: SnipMode
    private let done: (CGImage?) -> Void
    private var overlays: [OverlayWindow] = []
    private(set) var windows: [ScreenWindow] = []
    private var finished = false

    init(mode: SnipMode, done: @escaping (CGImage?) -> Void) {
        self.mode = mode
        self.done = done
    }

    func start() {
        windows = Self.listWindows()
        Task {
            do {
                let shots = try await grabScreens()
                if shots.isEmpty { finish(nil); return }
                show(shots)
            } catch {
                finish(nil)
                let a = NSAlert()
                a.messageText = "Snip couldn't capture the screen"
                a.informativeText = error.localizedDescription
                NSApp.activate()
                a.runModal()
            }
        }
    }

    private func grabScreens() async throws -> [(NSScreen, CGImage)] {
        let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
        let pid = ProcessInfo.processInfo.processIdentifier
        let mine = content.applications.filter { $0.processID == pid }
        var out: [(NSScreen, CGImage)] = []
        for display in content.displays {
            guard let screen = NSScreen.screens.first(where: { $0.displayID == display.displayID }) else { continue }
            let scale = screen.backingScaleFactor
            let filter = SCContentFilter(display: display, excludingApplications: mine, exceptingWindows: [])
            let cfg = SCStreamConfiguration()
            cfg.width = Int(CGFloat(display.width) * scale)
            cfg.height = Int(CGFloat(display.height) * scale)
            cfg.showsCursor = false
            let img = try await SCScreenshotManager.captureImage(contentFilter: filter, configuration: cfg)
            out.append((screen, img))
        }
        return out
    }

    private func show(_ shots: [(NSScreen, CGImage)]) {
        let mouse = NSEvent.mouseLocation
        let barIndex = shots.firstIndex { NSMouseInRect(mouse, $0.0.frame, false) } ?? 0
        for (i, shot) in shots.enumerated() {
            overlays.append(OverlayWindow.make(screen: shot.0, image: shot.1, session: self, withBar: i == barIndex))
        }
        NSApp.activate()
        for w in overlays { w.orderFrontRegardless() }
        overlays[barIndex].makeKey()
        overlays[barIndex].makeFirstResponder(overlays[barIndex].overlay)
    }

    func setMode(_ m: SnipMode) {
        mode = m
        Settings.shared.mode = m
        for w in overlays { w.overlay.modeChanged() }
    }

    func finish(_ image: CGImage?) {
        guard !finished else { return }
        finished = true
        for w in overlays { w.orderOut(nil) }
        // Release the windows on the next turn of the run loop, not inside their own event handler.
        let old = overlays
        overlays = []
        Task { @MainActor in _ = old.count }
        done(image)
    }

    /// Normal app windows, front to back.
    nonisolated static func listWindows() -> [ScreenWindow] {
        guard let info = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID)
                as? [[String: Any]] else { return [] }
        let me = ProcessInfo.processInfo.processIdentifier
        return info.compactMap { w in
            guard (w[kCGWindowLayer as String] as? NSNumber)?.intValue == 0,
                  (w[kCGWindowOwnerPID as String] as? NSNumber)?.int32Value != me,
                  let b = w[kCGWindowBounds as String] as? NSDictionary,
                  let r = CGRect(dictionaryRepresentation: b),
                  r.width > 40, r.height > 40 else { return nil }
            if let alpha = (w[kCGWindowAlpha as String] as? NSNumber)?.doubleValue, alpha < 0.05 { return nil }
            let name = (w[kCGWindowName as String] as? String) ?? ""
            let owner = (w[kCGWindowOwnerName as String] as? String) ?? ""
            return ScreenWindow(frame: r, title: name.isEmpty ? owner : name)
        }
    }
}

final class OverlayWindow: NSWindow {
    var overlay: OverlayView!

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }

    static func make(screen: NSScreen, image: CGImage, session: CaptureSession, withBar: Bool) -> OverlayWindow {
        let w = OverlayWindow(contentRect: screen.frame, styleMask: .borderless, backing: .buffered, defer: false)
        w.isReleasedWhenClosed = false
        w.level = .screenSaver
        w.backgroundColor = .black
        w.isOpaque = true
        w.hasShadow = false
        w.acceptsMouseMovedEvents = true
        w.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        let v = OverlayView(frame: NSRect(origin: .zero, size: screen.frame.size), image: image, screen: screen, session: session)
        w.overlay = v
        w.contentView = v
        w.setFrame(screen.frame, display: false)
        if withBar { v.addBar() }
        return w
    }
}

final class OverlayView: NSView {
    let image: CGImage
    private let nsImage: NSImage
    private let screenCG: CGRect
    private weak var session: CaptureSession?
    private var start: CGPoint?
    private var selection: CGRect?
    private var path: [CGPoint] = []
    private var hover: ScreenWindow?
    private var hint: HintPill?
    private var bar: ModeBar?

    init(frame: NSRect, image: CGImage, screen: NSScreen, session: CaptureSession) {
        self.image = image
        self.nsImage = NSImage(cgImage: image, size: frame.size)
        self.screenCG = CGDisplayBounds(screen.displayID)
        self.session = session
        super.init(frame: frame)
        addTrackingArea(NSTrackingArea(rect: .zero, options: [.activeAlways, .mouseMoved, .inVisibleRect, .cursorUpdate],
                                       owner: self, userInfo: nil))
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    private var mode: SnipMode { session?.mode ?? .rect }
    private var pxScale: CGFloat { CGFloat(image.width) / max(1, bounds.width) }

    func addBar() {
        guard let session else { return }
        let b = ModeBar(session: session)
        b.translatesAutoresizingMaskIntoConstraints = false
        addSubview(b)
        let h = HintPill(text: mode.hint)
        h.translatesAutoresizingMaskIntoConstraints = false
        addSubview(h)
        NSLayoutConstraint.activate([
            b.centerXAnchor.constraint(equalTo: centerXAnchor),
            b.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -56),
            h.centerXAnchor.constraint(equalTo: centerXAnchor),
            h.topAnchor.constraint(equalTo: topAnchor, constant: 52),
        ])
        bar = b
        hint = h
    }

    func modeChanged() {
        selection = nil
        start = nil
        path = []
        hover = nil
        hint?.text = mode.hint
        bar?.refresh()
        if mode == .window, let w = window { updateHover(convert(w.mouseLocationOutsideOfEventStream, from: nil)) }
        needsDisplay = true
    }

    /// Used by the demo to show a selection in progress.
    func demoSelect(_ r: CGRect) {
        selection = r
        needsDisplay = true
    }

    override func resetCursorRects() { addCursorRect(bounds, cursor: .crosshair) }
    override func cursorUpdate(with event: NSEvent) { NSCursor.crosshair.set() }

    // MARK: drawing

    override func draw(_ dirtyRect: NSRect) {
        nsImage.draw(in: bounds, from: .zero, operation: .copy, fraction: 1, respectFlipped: true, hints: nil)
        let dim = NSColor.black.withAlphaComponent(mode == .full ? 0.12 : mode == .window ? 0.22 : 0.38)
        switch mode {
        case .rect:
            let p = NSBezierPath(rect: bounds)
            if let s = selection {
                p.append(NSBezierPath(rect: s))
                p.windingRule = .evenOdd
            }
            dim.setFill()
            p.fill()
            if let s = selection { drawSelection(s) }
        case .freeform:
            dim.setFill()
            bounds.fill(using: .sourceOver)
            if path.count > 1 {
                let bp = freeformPath()
                NSGraphicsContext.saveGraphicsState()
                bp.addClip()
                nsImage.draw(in: bounds, from: .zero, operation: .copy, fraction: 1, respectFlipped: true, hints: nil)
                NSGraphicsContext.restoreGraphicsState()
                NSColor.black.withAlphaComponent(0.35).setStroke()
                bp.lineWidth = 3
                bp.stroke()
                NSColor.white.setStroke()
                bp.lineWidth = 1.5
                bp.stroke()
            }
        case .window:
            dim.setFill()
            bounds.fill(using: .sourceOver)
            if let h = hover {
                let r = localRect(h.frame)
                NSColor.systemBlue.withAlphaComponent(0.22).setFill()
                r.fill(using: .sourceOver)
                let bp = NSBezierPath(rect: r.insetBy(dx: 1.5, dy: 1.5))
                bp.lineWidth = 3
                NSColor.systemBlue.setStroke()
                bp.stroke()
                if !h.title.isEmpty { pill(h.title, centeredAt: CGPoint(x: r.midX, y: r.midY)) }
            }
        case .full:
            dim.setFill()
            bounds.fill(using: .sourceOver)
        }
    }

    private func drawSelection(_ s: CGRect) {
        let outline = NSBezierPath(rect: s)
        NSColor.black.withAlphaComponent(0.35).setStroke()
        outline.lineWidth = 3
        outline.stroke()
        NSColor.white.setStroke()
        outline.lineWidth = 1.2
        outline.stroke()
        for p in handlePoints(s) {
            let h = NSBezierPath(ovalIn: CGRect(x: p.x - 4.5, y: p.y - 4.5, width: 9, height: 9))
            NSColor.white.setFill()
            h.fill()
            NSColor.black.withAlphaComponent(0.3).setStroke()
            h.lineWidth = 0.8
            h.stroke()
        }
        let label = "\(Int((s.width * pxScale).rounded())) × \(Int((s.height * pxScale).rounded()))"
        pill(label, centeredAt: CGPoint(x: min(s.maxX, bounds.maxX - 60), y: min(s.maxY + 22, bounds.maxY - 16)))
    }

    private func handlePoints(_ r: CGRect) -> [CGPoint] {
        [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.midX, y: r.minY), CGPoint(x: r.maxX, y: r.minY),
         CGPoint(x: r.maxX, y: r.midY), CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.midX, y: r.maxY),
         CGPoint(x: r.minX, y: r.maxY), CGPoint(x: r.minX, y: r.midY)]
    }

    private func pill(_ text: String, centeredAt c: CGPoint) {
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.systemFont(ofSize: 12, weight: .medium),
            .foregroundColor: NSColor.white,
        ]
        let size = (text as NSString).size(withAttributes: attrs)
        let r = CGRect(x: c.x - size.width / 2 - 10, y: c.y - size.height / 2 - 4, width: size.width + 20, height: size.height + 8)
        NSColor.black.withAlphaComponent(0.72).setFill()
        NSBezierPath(roundedRect: r, xRadius: r.height / 2, yRadius: r.height / 2).fill()
        (text as NSString).draw(at: CGPoint(x: r.minX + 10, y: r.minY + 4), withAttributes: attrs)
    }

    private func freeformPath() -> NSBezierPath {
        let bp = NSBezierPath()
        bp.move(to: path[0])
        for p in path.dropFirst() { bp.line(to: p) }
        bp.close()
        bp.lineJoinStyle = .round
        return bp
    }

    private func localRect(_ g: CGRect) -> CGRect {
        CGRect(x: g.minX - screenCG.minX, y: g.minY - screenCG.minY, width: g.width, height: g.height)
    }

    // MARK: input

    override func mouseDown(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        switch mode {
        case .rect:
            start = p
            selection = nil
        case .freeform:
            path = [p]
        case .window:
            updateHover(p)
            if let h = hover { session?.finish(crop(localRect(h.frame).intersection(bounds))) }
        case .full:
            session?.finish(image)
        }
        needsDisplay = true
    }

    override func mouseDragged(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil).clamped(to: bounds)
        switch mode {
        case .rect:
            guard let s = start else { break }
            var w = p.x - s.x, h = p.y - s.y
            if e.modifierFlags.contains(.shift) {
                let m = max(abs(w), abs(h))
                w = w < 0 ? -m : m
                h = h < 0 ? -m : m
            }
            selection = CGRect(x: s.x, y: s.y, width: w, height: h).standardized
        case .freeform:
            path.append(p)
        default:
            break
        }
        needsDisplay = true
    }

    override func mouseUp(with e: NSEvent) {
        switch mode {
        case .rect:
            if let s = selection, s.width >= 4, s.height >= 4 {
                session?.finish(crop(s))
            } else {
                selection = nil
                start = nil
            }
        case .freeform:
            if path.count > 3 { session?.finish(freeform()) } else { path = [] }
        default:
            break
        }
        needsDisplay = true
    }

    override func mouseMoved(with e: NSEvent) {
        if mode == .window { updateHover(convert(e.locationInWindow, from: nil)) }
    }

    override func rightMouseDown(with e: NSEvent) { session?.finish(nil) }

    override func keyDown(with e: NSEvent) {
        switch e.keyCode {
        case 53: session?.finish(nil)                                      // Esc
        case 36, 76: if mode == .full { session?.finish(image) }           // Return / Enter
        default: super.keyDown(with: e)
        }
    }

    override func cancelOperation(_ sender: Any?) { session?.finish(nil) }

    private func updateHover(_ p: CGPoint) {
        let g = CGPoint(x: p.x + screenCG.minX, y: p.y + screenCG.minY)
        let h = session?.windows.first { $0.frame.contains(g) }
        if h?.frame != hover?.frame {
            hover = h
            needsDisplay = true
        }
    }

    // MARK: result

    private func crop(_ r: CGRect) -> CGImage? {
        let s = pxScale
        let px = CGRect(x: r.minX * s, y: r.minY * s, width: r.width * s, height: r.height * s)
            .integral.intersection(CGRect(origin: .zero, size: image.size))
        guard px.width >= 1, px.height >= 1 else { return nil }
        return image.cropping(to: px)
    }

    private func freeform() -> CGImage? {
        let s = pxScale
        let pts = path.map { CGPoint(x: $0.x * s, y: $0.y * s) }
        let box = pts.reduce(CGRect.null) { $0.union(CGRect(origin: $1, size: .zero)) }
            .integral.intersection(CGRect(origin: .zero, size: image.size))
        guard box.width >= 2, box.height >= 2, let ctx = makeContext(box.size) else { return nil }
        ctx.translateBy(x: -box.minX, y: -box.minY)
        ctx.beginPath()
        ctx.addLines(between: pts)
        ctx.closePath()
        ctx.clip()
        drawUpright(image, in: CGRect(origin: .zero, size: image.size), ctx)
        return ctx.makeImage()
    }
}

/// The dark floating bar at the bottom: cancel, the Snip badge, and the four modes.
final class ModeBar: NSVisualEffectView {
    private weak var session: CaptureSession?
    private var buttons: [(SnipMode, NSButton)] = []

    init(session: CaptureSession) {
        self.session = session
        super.init(frame: .zero)
        material = .hudWindow
        blendingMode = .withinWindow
        state = .active
        appearance = NSAppearance(named: .darkAqua)
        wantsLayer = true
        layer?.cornerRadius = 16
        layer?.masksToBounds = true

        let close = NSButton(image: symbol("xmark", 11, weight: .bold), target: self, action: #selector(cancel))
        close.isBordered = false
        close.contentTintColor = .white
        close.wantsLayer = true
        close.layer?.backgroundColor = NSColor.white.withAlphaComponent(0.16).cgColor
        close.layer?.cornerRadius = 13
        close.toolTip = "Cancel (Esc)"
        close.translatesAutoresizingMaskIntoConstraints = false
        close.widthAnchor.constraint(equalToConstant: 26).isActive = true
        close.heightAnchor.constraint(equalToConstant: 26).isActive = true

        let logo = NSImageView(image: AppIcon.image(size: 64))
        logo.translatesAutoresizingMaskIntoConstraints = false
        logo.widthAnchor.constraint(equalToConstant: 28).isActive = true
        logo.heightAnchor.constraint(equalToConstant: 28).isActive = true
        let name = NSTextField(labelWithString: "Snip")
        name.font = .systemFont(ofSize: 13, weight: .semibold)
        name.textColor = .white

        let stack = NSStackView(views: [close, logo, name, Self.divider()])
        stack.spacing = 8
        stack.setCustomSpacing(4, after: logo)
        stack.edgeInsets = NSEdgeInsets(top: 6, left: 10, bottom: 6, right: 6)
        for m in [SnipMode.full, .window, .rect, .freeform] {
            let b = NSButton(title: m.title, image: symbol(m.symbol, 18), target: self, action: #selector(pick(_:)))
            b.imagePosition = .imageAbove
            b.isBordered = false
            b.contentTintColor = .white
            b.wantsLayer = true
            b.layer?.cornerRadius = 9
            b.translatesAutoresizingMaskIntoConstraints = false
            b.widthAnchor.constraint(equalToConstant: 86).isActive = true
            b.heightAnchor.constraint(equalToConstant: 52).isActive = true
            buttons.append((m, b))
            stack.addArrangedSubview(b)
            if m == .full { stack.addArrangedSubview(Self.divider()) }
        }
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
        ])
        refresh()
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    private static func divider() -> NSView {
        let v = NSBox()
        v.boxType = .custom
        v.fillColor = NSColor.white.withAlphaComponent(0.2)
        v.borderWidth = 0
        v.translatesAutoresizingMaskIntoConstraints = false
        v.widthAnchor.constraint(equalToConstant: 1).isActive = true
        v.heightAnchor.constraint(equalToConstant: 30).isActive = true
        return v
    }

    func refresh() {
        for (m, b) in buttons {
            let on = m == session?.mode
            b.layer?.backgroundColor = on ? NSColor.systemBlue.cgColor : NSColor.clear.cgColor
            b.attributedTitle = NSAttributedString(string: m.title, attributes: [
                .font: NSFont.systemFont(ofSize: 11, weight: on ? .semibold : .regular),
                .foregroundColor: NSColor.white.withAlphaComponent(on ? 1 : 0.8),
            ])
        }
    }

    @objc private func pick(_ sender: NSButton) {
        guard let m = buttons.first(where: { $0.1 === sender })?.0 else { return }
        session?.setMode(m)
    }

    @objc private func cancel() { session?.finish(nil) }
}

/// The instruction pill at the top of the screen; clicks pass through it.
final class HintPill: NSVisualEffectView {
    private let label = NSTextField(labelWithString: "")

    var text: String {
        get { label.stringValue }
        set { label.stringValue = newValue }
    }

    init(text: String) {
        super.init(frame: .zero)
        material = .hudWindow
        blendingMode = .withinWindow
        state = .active
        appearance = NSAppearance(named: .darkAqua)
        wantsLayer = true
        label.font = .systemFont(ofSize: 13, weight: .medium)
        label.textColor = .white
        label.stringValue = text
        label.translatesAutoresizingMaskIntoConstraints = false
        addSubview(label)
        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 16),
            label.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -16),
            label.topAnchor.constraint(equalTo: topAnchor, constant: 7),
            label.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -7),
        ])
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func layout() {
        super.layout()
        layer?.cornerRadius = bounds.height / 2
    }

    override func hitTest(_ point: NSPoint) -> NSView? { nil }
}
