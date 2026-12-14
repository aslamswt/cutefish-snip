import AppKit

@MainActor
protocol CanvasDelegate: AnyObject {
    func canvasChanged()
    func canvasToolChanged()
    func canvasZoomChanged()
}

/// Shows the snip with its marks and handles every drawing tool.
final class CanvasView: NSView, NSTextFieldDelegate {
    weak var delegate: CanvasDelegate?
    let base: CGImage
    private(set) var history: [Doc]
    private(set) var index = 0
    var savedIndex = 0
    var doc: Doc { history[index] }
    var isDirty: Bool { index != savedIndex }
    var canUndo: Bool { index > 0 }
    var canRedo: Bool { index < history.count - 1 }

    var tool: Tool = .pen {
        didSet { toolDidChange(oldValue) }
    }
    var colors: [Tool: NSColor] = [:]
    var sizes: [Tool: CGFloat] = [:]
    var fills: [Tool: Bool] = [:]

    private(set) var zoom: CGFloat = 1
    private var pan = CGPoint.zero
    private var fitMode = true
    private var current: Mark?
    private(set) var cropDraft = CGRect.zero
    private var cropDrag: (handle: Int, start: CGPoint, orig: CGRect)?
    private var toolBeforeCrop: Tool = .pen
    private var erasing = false
    private var textField: NSTextField?
    private var textOrigin = CGPoint.zero
    private var hiddenMark: Int?

    private let padTop: CGFloat = 24, padBottom: CGFloat = 92, padX: CGFloat = 28

    init(image: CGImage) {
        base = image
        history = [Doc(crop: CGRect(origin: .zero, size: image.size))]
        super.init(frame: .zero)
        for t in Tool.allCases { colors[t] = Palette.colors[2] }
        colors[.highlighter] = Palette.colors[4]
        sizes = [.pen: 4, .highlighter: 18, .line: 4, .arrow: 5, .rect: 4, .ellipse: 4, .text: 28, .pixelate: 12]
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    var color: NSColor { colors[tool] ?? Palette.colors[2] }
    var size: CGFloat { sizes[tool] ?? 4 }
    var fill: Bool { fills[tool] ?? false }

    func setColor(_ c: NSColor) {
        colors[tool] = c
        textField?.textColor = c
        delegate?.canvasToolChanged()
    }

    func setSize(_ s: CGFloat) {
        sizes[tool] = s
        layoutTextField()
        delegate?.canvasToolChanged()
    }

    func setFill(_ f: Bool) {
        fills[tool] = f
        delegate?.canvasToolChanged()
    }

    // MARK: geometry

    /// The part of the image on screen: the crop, or the whole image while cropping.
    var shown: CGRect { tool == .crop ? CGRect(origin: .zero, size: base.size) : doc.crop }

    private var available: CGRect {
        CGRect(x: padX, y: padTop, width: max(10, bounds.width - 2 * padX), height: max(10, bounds.height - padTop - padBottom))
    }

    private var backingScale: CGFloat { window?.backingScaleFactor ?? 2 }

    private var fitZoom: CGFloat {
        let a = available, s = shown
        return min(a.width / max(1, s.width), a.height / max(1, s.height), 1 / backingScale)
    }

    var zoomPercent: Int { Int((zoom * backingScale * 100).rounded()) }

    private var origin: CGPoint {
        let a = available, w = shown.width * zoom, h = shown.height * zoom
        var x = a.midX - w / 2, y = a.midY - h / 2
        if w > a.width { x = min(a.minX, max(a.maxX - w, x + pan.x)) }
        if h > a.height { y = min(a.minY, max(a.maxY - h, y + pan.y)) }
        return CGPoint(x: x.rounded(), y: y.rounded())
    }

    func toView(_ p: CGPoint) -> CGPoint {
        let o = origin
        return CGPoint(x: o.x + (p.x - shown.minX) * zoom, y: o.y + (p.y - shown.minY) * zoom)
    }

    func toImage(_ v: CGPoint) -> CGPoint {
        let o = origin
        return CGPoint(x: shown.minX + (v.x - o.x) / zoom, y: shown.minY + (v.y - o.y) / zoom)
    }

    private func viewRect(_ r: CGRect) -> CGRect {
        let a = toView(r.origin)
        return CGRect(x: a.x, y: a.y, width: r.width * zoom, height: r.height * zoom)
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        if fitMode { zoom = fitZoom }
        refresh()
    }

    override func viewDidChangeBackingProperties() {
        super.viewDidChangeBackingProperties()
        if fitMode { zoom = fitZoom }
        refresh()
    }

    func zoomToFit() {
        fitMode = true
        pan = .zero
        zoom = fitZoom
        refresh()
    }

    func setZoomPercent(_ percent: CGFloat) { zoomTo(percent / 100 / backingScale, around: nil) }
    func zoomStep(_ factor: CGFloat) { zoomTo(zoom * factor, around: nil) }

    private func zoomTo(_ z: CGFloat, around v: CGPoint?) {
        let anchor = v ?? CGPoint(x: available.midX, y: available.midY)
        let before = toImage(anchor)
        fitMode = false
        zoom = max(0.02, min(z, 16 / backingScale))
        let after = toView(before)
        pan.x += anchor.x - after.x
        pan.y += anchor.y - after.y
        normalizePan()
        refresh()
    }

    private func normalizePan() {
        let a = available, w = shown.width * zoom, h = shown.height * zoom
        let o = origin
        pan.x = w > a.width ? o.x - (a.midX - w / 2) : 0
        pan.y = h > a.height ? o.y - (a.midY - h / 2) : 0
    }

    private func refresh() {
        needsDisplay = true
        layoutTextField()
        window?.invalidateCursorRects(for: self)
        delegate?.canvasZoomChanged()
    }

    override func scrollWheel(with e: NSEvent) {
        if e.modifierFlags.contains(.command) {
            zoomTo(zoom * (e.scrollingDeltaY > 0 ? 1.1 : 1 / 1.1), around: convert(e.locationInWindow, from: nil))
            return
        }
        pan.x += e.scrollingDeltaX
        pan.y += e.scrollingDeltaY
        normalizePan()
        refresh()
    }

    override func magnify(with e: NSEvent) {
        zoomTo(zoom * (1 + e.magnification), around: convert(e.locationInWindow, from: nil))
    }

    override func resetCursorRects() {
        let cursor: NSCursor
        switch tool {
        case .text: cursor = .iBeam
        case .eraser: cursor = .pointingHand
        default: cursor = .crosshair
        }
        addCursorRect(viewRect(shown).intersection(visibleRect), cursor: cursor)
    }

    // MARK: drawing

    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }
        let r = viewRect(shown)
        ctx.saveGState()
        ctx.setShadow(offset: CGSize(width: 0, height: -6), blur: 26, color: NSColor.black.withAlphaComponent(0.22).cgColor)
        ctx.setFillColor(NSColor.white.cgColor)
        ctx.fill(r)
        ctx.restoreGState()

        ctx.saveGState()
        ctx.clip(to: r)
        ctx.translateBy(x: r.minX, y: r.minY)
        ctx.scaleBy(x: zoom, y: zoom)
        ctx.translateBy(x: -shown.minX, y: -shown.minY)
        ctx.interpolationQuality = zoom * backingScale > 1.5 ? .none : .high
        drawUpright(base, in: CGRect(origin: .zero, size: base.size), ctx)
        for (i, m) in doc.marks.enumerated() where i != hiddenMark { Renderer.draw(m, base: base, in: ctx) }
        if let c = current { Renderer.draw(c, base: base, in: ctx) }
        ctx.restoreGState()

        NSColor.black.withAlphaComponent(0.10).setStroke()
        NSBezierPath(rect: r.insetBy(dx: -0.5, dy: -0.5)).stroke()
        if tool == .crop { drawCropUI(full: r) }
    }

    private func handlePoints(_ r: CGRect) -> [CGPoint] {
        [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.midX, y: r.minY), CGPoint(x: r.maxX, y: r.minY),
         CGPoint(x: r.maxX, y: r.midY), CGPoint(x: r.maxX, y: r.maxY), CGPoint(x: r.midX, y: r.maxY),
         CGPoint(x: r.minX, y: r.maxY), CGPoint(x: r.minX, y: r.midY)]
    }

    private func drawCropUI(full: CGRect) {
        let c = viewRect(cropDraft)
        let shade = NSBezierPath(rect: full)
        shade.append(NSBezierPath(rect: c))
        shade.windingRule = .evenOdd
        NSColor.black.withAlphaComponent(0.5).setFill()
        shade.fill()
        let thirds = NSBezierPath()
        for i in 1...2 {
            let x = c.minX + c.width * CGFloat(i) / 3, y = c.minY + c.height * CGFloat(i) / 3
            thirds.move(to: CGPoint(x: x, y: c.minY)); thirds.line(to: CGPoint(x: x, y: c.maxY))
            thirds.move(to: CGPoint(x: c.minX, y: y)); thirds.line(to: CGPoint(x: c.maxX, y: y))
        }
        NSColor.white.withAlphaComponent(0.4).setStroke()
        thirds.lineWidth = 0.8
        thirds.stroke()
        let border = NSBezierPath(rect: c)
        border.lineWidth = 1.5
        NSColor.white.setStroke()
        border.stroke()
        for p in handlePoints(c) {
            let h = NSBezierPath(ovalIn: CGRect(x: p.x - 5.5, y: p.y - 5.5, width: 11, height: 11))
            NSColor.white.setFill()
            h.fill()
            NSColor.black.withAlphaComponent(0.3).setStroke()
            h.lineWidth = 0.8
            h.stroke()
        }
    }

    // MARK: history

    func push(_ d: Doc) {
        if index + 1 < history.count { history.removeSubrange((index + 1)...) }
        if savedIndex > index { savedIndex = -1 }
        history.append(d)
        index += 1
        changed()
    }

    func undo() {
        commitText()
        guard canUndo else { return }
        index -= 1
        cropDraft = doc.crop
        afterHistoryMove()
    }

    func redo() {
        commitText()
        guard canRedo else { return }
        index += 1
        cropDraft = doc.crop
        afterHistoryMove()
    }

    private func afterHistoryMove() {
        if fitMode { zoom = fitZoom }
        refresh()
        changed()
    }

    private func changed() {
        needsDisplay = true
        delegate?.canvasChanged()
    }

    func eraseAll() {
        guard !doc.marks.isEmpty else { return }
        var d = doc
        d.marks.removeAll()
        push(d)
    }

    // MARK: tools

    private func toolDidChange(_ old: Tool) {
        guard old != tool else { return }
        commitText()
        current = nil
        if tool == .crop {
            toolBeforeCrop = old
            cropDraft = doc.crop
        }
        if fitMode { zoom = fitZoom }
        refresh()
        delegate?.canvasToolChanged()
    }

    func applyCrop() {
        guard tool == .crop, cropDraft.width >= 2, cropDraft.height >= 2 else { return }
        if cropDraft != doc.crop {
            var d = doc
            d.crop = cropDraft
            push(d)
        }
        tool = toolBeforeCrop
    }

    func cancelCrop() { tool = toolBeforeCrop }

    func setCropDraft(_ r: CGRect) {
        cropDraft = r.integral.intersection(CGRect(origin: .zero, size: base.size))
        changed()
    }

    func resetCrop() {
        cropDraft = CGRect(origin: .zero, size: base.size)
        changed()
    }

    // MARK: mouse

    override func mouseDown(with e: NSEvent) {
        if textField != nil {
            commitText()
            if tool == .text { return }
        }
        window?.makeFirstResponder(self)
        let v = convert(e.locationInWindow, from: nil)
        let p = toImage(v)
        erasing = false
        switch tool {
        case .crop:
            beginCrop(view: v, image: p)
        case .eraser:
            erase(at: p)
        case .text:
            let tol = 4 / zoom
            if let i = doc.marks.lastIndex(where: { $0.kind == .text && $0.hit(p, tolerance: tol) }) {
                let m = doc.marks[i]
                colors[.text] = m.color
                sizes[.text] = m.width
                hiddenMark = i
                delegate?.canvasToolChanged()
                openText(at: m.points[0], text: m.text)
            } else {
                openText(at: p, text: "")
            }
        case .pen, .highlighter:
            current = Mark(kind: tool.markKind, points: [p], color: color, width: size)
        default:
            current = Mark(kind: tool.markKind, points: [p, p], color: color, width: size, filled: fill)
        }
        needsDisplay = true
    }

    override func mouseDragged(with e: NSEvent) {
        let v = convert(e.locationInWindow, from: nil)
        var p = toImage(v)
        switch tool {
        case .crop:
            dragCrop(p)
        case .eraser:
            erase(at: p)
        case .text:
            break
        case .pen, .highlighter:
            guard var c = current else { break }
            if e.modifierFlags.contains(.shift), let first = c.points.first {
                c.points = [first, snap(first, p)]
            } else {
                c.points.append(p)
            }
            current = c
        default:
            guard var c = current else { break }
            let a = c.points[0]
            if e.modifierFlags.contains(.shift) {
                p = [.rect, .ellipse, .pixelate].contains(tool) ? square(a, p) : snap(a, p)
            }
            c.points = [a, p]
            current = c
        }
        needsDisplay = true
    }

    override func mouseUp(with e: NSEvent) {
        switch tool {
        case .crop:
            cropDrag = nil
            changed()
        case .eraser:
            erasing = false
        default:
            guard let c = current else { break }
            current = nil
            var significant = true
            if c.kind != .pen && c.kind != .highlighter, c.points.count == 2 {
                significant = hypot(c.points[1].x - c.points[0].x, c.points[1].y - c.points[0].y) * zoom >= 3
            }
            if significant {
                var d = doc
                d.marks.append(c)
                push(d)
            }
        }
        needsDisplay = true
    }

    private func snap(_ a: CGPoint, _ b: CGPoint) -> CGPoint {
        let len = hypot(b.x - a.x, b.y - a.y)
        let step = CGFloat.pi / 4
        let angle = (atan2(b.y - a.y, b.x - a.x) / step).rounded() * step
        return CGPoint(x: a.x + cos(angle) * len, y: a.y + sin(angle) * len)
    }

    private func square(_ a: CGPoint, _ b: CGPoint) -> CGPoint {
        let m = max(abs(b.x - a.x), abs(b.y - a.y))
        return CGPoint(x: a.x + (b.x < a.x ? -m : m), y: a.y + (b.y < a.y ? -m : m))
    }

    private func erase(at p: CGPoint) {
        guard let i = doc.marks.lastIndex(where: { $0.hit(p, tolerance: 6 / zoom) }) else { return }
        var d = doc
        d.marks.remove(at: i)
        if erasing {
            history[index] = d          // one undo step per drag
            changed()
        } else {
            erasing = true
            push(d)
        }
    }

    private func beginCrop(view v: CGPoint, image p: CGPoint) {
        let vr = viewRect(cropDraft)
        if let h = handlePoints(vr).firstIndex(where: { hypot($0.x - v.x, $0.y - v.y) <= 10 }) {
            cropDrag = (h, p, cropDraft)
        } else if vr.contains(v) {
            cropDrag = (8, p, cropDraft)
        } else {
            cropDrag = (9, p, CGRect(origin: p, size: .zero))
        }
    }

    private func dragCrop(_ raw: CGPoint) {
        guard let d = cropDrag else { return }
        let img = CGRect(origin: .zero, size: base.size)
        let p = raw.clamped(to: img)
        var r: CGRect
        switch d.handle {
        case 8:
            r = d.orig
            r.origin.x = min(max(0, d.orig.minX + p.x - d.start.x), img.maxX - r.width)
            r.origin.y = min(max(0, d.orig.minY + p.y - d.start.y), img.maxY - r.height)
        case 9:
            r = CGRect(x: min(d.start.x, p.x), y: min(d.start.y, p.y), width: abs(p.x - d.start.x), height: abs(p.y - d.start.y))
        default:
            var minX = d.orig.minX, minY = d.orig.minY, maxX = d.orig.maxX, maxY = d.orig.maxY
            if [0, 6, 7].contains(d.handle) { minX = min(p.x, maxX - 8) }
            if [2, 3, 4].contains(d.handle) { maxX = max(p.x, minX + 8) }
            if [0, 1, 2].contains(d.handle) { minY = min(p.y, maxY - 8) }
            if [4, 5, 6].contains(d.handle) { maxY = max(p.y, minY + 8) }
            r = CGRect(x: minX, y: minY, width: maxX - minX, height: maxY - minY)
        }
        cropDraft = r.integral.intersection(img)
        delegate?.canvasChanged()
        needsDisplay = true
    }

    // MARK: keyboard

    override func keyDown(with e: NSEvent) {
        if tool == .crop {
            switch e.keyCode {
            case 36, 76: applyCrop(); return
            case 53: cancelCrop(); return
            default: break
            }
        }
        let mods = e.modifierFlags.intersection([.command, .control, .option])
        if mods.isEmpty, let ch = e.charactersIgnoringModifiers?.lowercased(),
           let t = Tool.allCases.first(where: { $0.key == ch }) {
            tool = t
            return
        }
        super.keyDown(with: e)
    }

    // MARK: text

    private func openText(at p: CGPoint, text: String) {
        let f = NSTextField(string: text)
        f.isBordered = false
        f.drawsBackground = false
        f.focusRingType = .none
        f.textColor = colors[.text]
        f.delegate = self
        f.cell?.wraps = false
        f.cell?.isScrollable = true
        textOrigin = p
        addSubview(f)
        textField = f
        layoutTextField()
        window?.makeFirstResponder(f)
        needsDisplay = true
    }

    private func layoutTextField() {
        guard let f = textField else { return }
        let fontSize = max(6, (sizes[.text] ?? 28) * zoom)
        let font = NSFont.systemFont(ofSize: fontSize, weight: .semibold)
        f.font = font
        let textSize = (f.stringValue as NSString).size(withAttributes: [.font: font])
        let o = toView(textOrigin)
        f.frame = CGRect(x: o.x - 2, y: o.y, width: max(textSize.width + fontSize * 2, 80), height: ceil(fontSize * 1.3) + 2)
    }

    func controlTextDidChange(_ obj: Notification) { layoutTextField() }

    func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
        if commandSelector == #selector(NSResponder.insertNewline(_:)) {
            commitText()
            return true
        }
        if commandSelector == #selector(NSResponder.cancelOperation(_:)) {
            cancelText()
            return true
        }
        return false
    }

    func controlTextDidEndEditing(_ obj: Notification) { commitText() }

    var isEditingText: Bool { textField != nil }

    func commitText() {
        guard let f = textField else { return }
        textField = nil
        f.delegate = nil
        let s = f.stringValue
        f.removeFromSuperview()
        let empty = s.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        let m = Mark(kind: .text, points: [textOrigin], color: colors[.text] ?? Palette.colors[2],
                     width: sizes[.text] ?? 28, text: s)
        var d = doc
        if let h = hiddenMark, h < d.marks.count {
            if empty { d.marks.remove(at: h) } else { d.marks[h] = m }
            hiddenMark = nil
            push(d)
        } else if !empty {
            d.marks.append(m)
            push(d)
        }
        hiddenMark = nil
        window?.makeFirstResponder(self)
        needsDisplay = true
    }

    private func cancelText() {
        guard let f = textField else { return }
        textField = nil
        f.delegate = nil
        f.removeFromSuperview()
        hiddenMark = nil
        window?.makeFirstResponder(self)
        needsDisplay = true
    }

    /// The finished image (commits any text being typed first).
    func rendered() -> CGImage? {
        commitText()
        return Renderer.render(base: base, doc: doc)
    }
}
